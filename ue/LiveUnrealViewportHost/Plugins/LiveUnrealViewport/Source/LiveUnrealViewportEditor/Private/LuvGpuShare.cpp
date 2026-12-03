#include "LuvGpuShare.h"

#include "ID3D12DynamicRHI.h"
#include "LuvIpcInclude.h"
#include "LuvLog.h"
#include "RHICommandList.h"
#include "RHIUtilities.h"

#include "Windows/AllowWindowsPlatformTypes.h"
#include <d3d12.h>
#include "Windows/HideWindowsPlatformTypes.h"

using namespace luv::protocol;

static_assert(kGpuTextures == 6, "FLuvGpuShare::Pairs follows the protocol's pair count");

namespace
{
uint64 LuidValue(const LUID& Luid)
{
	return uint64(Luid.LowPart) | (uint64(uint32(Luid.HighPart)) << 32);
}

// A shared NT handle for the object, duplicated into the target process.
// Returns 0 on failure. The handle in this process is closed again.
uint64 ShareInto(ID3D12Device* Device, ID3D12DeviceChild* Object, HANDLE TargetProcess)
{
	HANDLE Local = nullptr;
	if (FAILED(Device->CreateSharedHandle(Object, nullptr, GENERIC_ALL, nullptr, &Local)) || !Local)
	{
		return 0;
	}
	HANDLE Remote = nullptr;
	const BOOL bOk = DuplicateHandle(GetCurrentProcess(), Local, TargetProcess, &Remote, 0, 0, DUPLICATE_SAME_ACCESS);
	CloseHandle(Local);
	return bOk ? uint64(reinterpret_cast<uintptr_t>(Remote)) : 0;
}

// Closes handles this process duplicated into the target process.
void CloseRemote(HANDLE TargetProcess, const TArray<uint64>& Handles)
{
	for (const uint64 Handle : Handles)
	{
		if (Handle != 0)
		{
			DuplicateHandle(TargetProcess, reinterpret_cast<HANDLE>(uintptr_t(Handle)), nullptr, nullptr, 0, 0, DUPLICATE_CLOSE_SOURCE);
		}
	}
}

void CloseRemote(uint32 Pid, const TArray<uint64>& Handles)
{
	if (Handles.Num() == 0)
	{
		return;
	}
	if (HANDLE Process = OpenProcess(PROCESS_DUP_HANDLE, 0, Pid))
	{
		CloseRemote(Process, Handles);
		CloseHandle(Process);
	}
}

// Set numbers are unique in this editor, so Maya never mistakes a new set
// for one it claimed before.
uint32 NextSetGen()
{
	static uint32 Counter = 0;
	Counter = (Counter + 1) & ~kGpuClaimRetired;
	return Counter == 0 ? ++Counter : Counter;
}
}  // namespace

FLuvGpuShare::FLuvGpuShare(luv::ipc::ServerSession& InServer) : Server(InServer)
{
}

FLuvGpuShare::~FLuvGpuShare()
{
	Release();
}

bool FLuvGpuShare::Available()
{
	if (RHIGetInterfaceType() != ERHIInterfaceType::D3D12)
	{
		return false;
	}
	ControlBlock* Control = Server.control();
	const uint32 MayaPid = Control ? luv::ipc::atomicLoad(Control->mayaPid) : 0;
	const uint32 MayaGpu = Control ? luv::ipc::atomicLoad(Control->mayaGpu) : 0;
	if (MayaPid == 0 || (MayaGpu != 1 && MayaGpu != kMayaGpuClaims))
	{
		return false;
	}
	if (bOff && OffForPid == MayaPid)
	{
		return false;
	}
	bOff = false;
	ID3D12Device* Device = GetID3D12DynamicRHI()->RHIGetDevice(0);
	return Device && LuidValue(Device->GetAdapterLuid()) == Control->mayaAdapterLuid;
}

int32 FLuvGpuShare::AcquirePair(FIntPoint Size, TFunctionRef<bool(int32)> InFlight)
{
	if (!Available())
	{
		return INDEX_NONE;
	}
	ControlBlock* Control = Server.control();
	const uint32 MayaPid = luv::ipc::atomicLoad(Control->mayaPid);
	const uint32 Attach = Server.attachCount();
	if (Size != BuiltSize || MayaPid != BuiltPid || Attach != BuiltAttach || !UeFence)
	{
		// Frames still on the GPU use the old set; rebuild once they are out.
		for (int32 Pair = 0; Pair < int32(kGpuTextures); ++Pair)
		{
			if (UeFence && InFlight(Pair))
			{
				return INDEX_NONE;
			}
		}
		if (!Rebuild(Size, MayaPid))
		{
			return INDEX_NONE;
		}
		BuiltAttach = Attach;
	}
	const uint64 MayaDone = MayaFence->GetCompletedValue();
	for (int32 Pair = 0; Pair < int32(kGpuTextures); ++Pair)
	{
		if (!InFlight(Pair) && !Server.gpuPairInUse(uint32(Pair)) && MayaDone >= luv::ipc::atomicLoad(Control->mayaRelease[Pair]))
		{
			return Pair;
		}
	}
	return INDEX_NONE;
}

uint64 FLuvGpuShare::EndFrame(FRHICommandListImmediate& RHICmdList, int32 Pair)
{
	const uint64 Value = ++UeValue;
	FTextureRHIRef ColorTexture = Pairs[Pair].Color;
	FTextureRHIRef DepthTexture = Pairs[Pair].Depth;
	TRefCountPtr<ID3D12Fence> Fence = UeFence;
	RHICmdList.EnqueueLambda([ColorTexture, DepthTexture, Fence, Value](FRHICommandListImmediate& ExecutingCmdList) {
		ID3D12DynamicRHI* D3D12 = GetID3D12DynamicRHI();
		// Maya's device reads the textures; leave them in the common state.
		D3D12->RHITransitionResource(ExecutingCmdList, ColorTexture, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES);
		D3D12->RHITransitionResource(ExecutingCmdList, DepthTexture, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES);
		D3D12->RHISignalManualFence(ExecutingCmdList, Fence.GetReference(), Value);
	});
	return Value;
}

bool FLuvGpuShare::IsDone(uint64 Value) const
{
	return UeFence && UeFence->GetCompletedValue() >= Value;
}

bool FLuvGpuShare::Rebuild(FIntPoint Size, uint32 MayaPid)
{
	Release();
	ControlBlock* Control = Server.control();
	ID3D12Device* Device = GetID3D12DynamicRHI()->RHIGetDevice(0);
	HANDLE MayaProcess = OpenProcess(PROCESS_DUP_HANDLE, 0, MayaPid);
	if (!Device || !MayaProcess)
	{
		if (MayaProcess)
		{
			CloseHandle(MayaProcess);
		}
		TurnOff(TEXT("cannot reach the Maya process"));
		return false;
	}

	bool bOk = true;
	TArray<uint64> Duplicated;  // every handle put into Maya by this attempt
	uint64 ColorHandles[kGpuTextures] = {};
	uint64 DepthHandles[kGpuTextures] = {};
	for (int32 Pair = 0; Pair < int32(kGpuTextures) && bOk; ++Pair)
	{
		for (int32 Plane = 0; Plane < 2 && bOk; ++Plane)
		{
			const bool bColor = Plane == 0;
			D3D12_RESOURCE_DESC Desc = {};
			Desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
			Desc.Width = uint64(Size.X);
			Desc.Height = uint32(Size.Y);
			Desc.DepthOrArraySize = 1;
			Desc.MipLevels = 1;
			Desc.Format = bColor ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R32_FLOAT;
			Desc.SampleDesc.Count = 1;
			Desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
			Desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
			D3D12_HEAP_PROPERTIES Heap = {};
			Heap.Type = D3D12_HEAP_TYPE_DEFAULT;
			TRefCountPtr<ID3D12Resource> Resource;
			if (FAILED(Device->CreateCommittedResource(&Heap, D3D12_HEAP_FLAG_SHARED, &Desc, D3D12_RESOURCE_STATE_COMMON, nullptr,
					IID_PPV_ARGS(Resource.GetInitReference()))))
			{
				bOk = false;
				break;
			}
			const uint64 Handle = ShareInto(Device, Resource, MayaProcess);
			Duplicated.Add(Handle);
			if (Handle == 0)
			{
				bOk = false;
				break;
			}
			FTextureRHIRef Texture = GetID3D12DynamicRHI()->RHICreateTexture2DFromResource(
				bColor ? PF_B8G8R8A8 : PF_R32_FLOAT, TexCreate_Shared | TexCreate_ShaderResource | TexCreate_RenderTargetable,
				FClearValueBinding::None, Resource);
			if (!Texture)
			{
				bOk = false;
				break;
			}
			(bColor ? Pairs[Pair].Color : Pairs[Pair].Depth) = Texture;
			(bColor ? ColorHandles : DepthHandles)[Pair] = Handle;
		}
	}

	uint64 UeFenceHandle = 0;
	uint64 MayaFenceHandle = 0;
	if (bOk)
	{
		TRefCountPtr<ID3D12Fence> NewUeFence;
		TRefCountPtr<ID3D12Fence> NewMayaFence;
		bOk = SUCCEEDED(Device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(NewUeFence.GetInitReference())))
			&& SUCCEEDED(Device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(NewMayaFence.GetInitReference())));
		if (bOk)
		{
			UeFenceHandle = ShareInto(Device, NewUeFence, MayaProcess);
			MayaFenceHandle = ShareInto(Device, NewMayaFence, MayaProcess);
			Duplicated.Add(UeFenceHandle);
			Duplicated.Add(MayaFenceHandle);
			bOk = UeFenceHandle != 0 && MayaFenceHandle != 0;
			UeFence = NewUeFence;
			MayaFence = NewMayaFence;
		}
	}
	if (!bOk)
	{
		// Never published, so Maya cannot hold any of them.
		CloseRemote(MayaProcess, Duplicated);
	}
	CloseHandle(MayaProcess);
	if (!bOk)
	{
		Release();
		TurnOff(TEXT("cannot create or share the textures"));
		return false;
	}

	// Maya picks the set up when gpuGen changes, so everything else is in place first.
	UeValue = 0;
	for (uint32 Pair = 0; Pair < kGpuTextures; ++Pair)
	{
		Control->colorHandle[Pair] = ColorHandles[Pair];
		Control->depthHandle[Pair] = DepthHandles[Pair];
		luv::ipc::atomicStore(Control->mayaRelease[Pair], uint64(0));
	}
	Control->ueFenceHandle = UeFenceHandle;
	Control->mayaFenceHandle = MayaFenceHandle;
	Control->gpuWidth = uint32(Size.X);
	Control->gpuHeight = uint32(Size.Y);
	Control->gpuPid = MayaPid;
	Gen = NextSetGen();
	RemoteHandles = MoveTemp(Duplicated);
	bMayaClaims = luv::ipc::atomicLoad(Control->mayaGpu) == kMayaGpuClaims;
	luv::ipc::atomicStore(Control->gpuGen, Gen);
	BuiltSize = Size;
	BuiltPid = MayaPid;
	UE_LOG(LogLiveUnrealViewport, Log, TEXT("Shared GPU textures for Maya (pid %u): %d pairs at %dx%d."), MayaPid, int32(kGpuTextures),
		Size.X, Size.Y);
	return true;
}

void FLuvGpuShare::RetireSet()
{
	ControlBlock* Control = Server.control();
	if (Gen == 0 || RemoteHandles.Num() == 0 || !Control)
	{
		RemoteHandles.Reset();
		return;
	}
	// Maya claims with a compare-exchange on gpuClaim: after this exchange it
	// can no longer claim the set, and the old value tells whether it did.
	const uint32 Previous = luv::ipc::atomicExchange(Control->gpuClaim, kGpuClaimRetired | Gen);
	if (bMayaClaims && Previous != Gen)
	{
		CloseRemote(BuiltPid, RemoteHandles);
	}
	RemoteHandles.Reset();
}

void FLuvGpuShare::Release()
{
	RetireSet();
	for (FPair& Pair : Pairs)
	{
		Pair.Color.SafeRelease();
		Pair.Depth.SafeRelease();
	}
	UeFence.SafeRelease();
	MayaFence.SafeRelease();
	BuiltSize = FIntPoint::ZeroValue;
	BuiltPid = 0;
	if (ControlBlock* Control = Server.control())
	{
		luv::ipc::atomicStore(Control->gpuGen, 0u);
	}
}

void FLuvGpuShare::TurnOff(const TCHAR* Why)
{
	ControlBlock* Control = Server.control();
	bOff = true;
	OffForPid = Control ? luv::ipc::atomicLoad(Control->mayaPid) : 0;
	UE_LOG(LogLiveUnrealViewport, Warning, TEXT("Shared GPU textures are off for this Maya session (%s); frames go through the CPU."), Why);
}
