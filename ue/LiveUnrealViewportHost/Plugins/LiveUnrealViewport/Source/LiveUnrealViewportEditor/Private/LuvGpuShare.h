// LuvGpuShare - the shared GPU texture pairs that carry frames to Maya without
// a CPU readback (protocol 1.6).
//
// UE creates kGpuTextures pairs of shared D3D12 textures (color BGRA8, linear
// depth R32F) and two shared fences, and duplicates their NT handles into the
// Maya process. Maya copies a pair into its own textures and signals its fence.
// A pair is written again only when Maya's fence has passed the value Maya
// stored for it, so neither GPU ever waits on the other.
//
// Render thread only.
#pragma once

#include "CoreMinimal.h"
#include "RHI.h"

struct ID3D12Fence;

namespace luv::ipc
{
class ServerSession;
}

class FLuvGpuShare
{
public:
	explicit FLuvGpuShare(luv::ipc::ServerSession& InServer);
	~FLuvGpuShare();

	// Picks a free pair for a frame of this size, rebuilding the set when the
	// size changed or a client attached (also the same Maya again). Returns INDEX_NONE when the shared
	// path is not available or no pair is free (the frame takes the CPU path).
	// InFlight: pairs of frames still on UE's GPU.
	int32 AcquirePair(FIntPoint Size, TFunctionRef<bool(int32)> InFlight);

	FRHITexture* Color(int32 Pair) const { return Pairs[Pair].Color; }
	FRHITexture* Depth(int32 Pair) const { return Pairs[Pair].Depth; }

	// After the frame's copies into the pair: hands both textures back to the
	// common state and signals UE's fence. Returns the fence value.
	uint64 EndFrame(FRHICommandListImmediate& RHICmdList, int32 Pair);

	// True once UE's fence has reached the value.
	bool IsDone(uint64 Value) const;

private:
	struct FPair
	{
		FTextureRHIRef Color;
		FTextureRHIRef Depth;
	};

	bool Available();
	bool Rebuild(FIntPoint Size, uint32 MayaPid);
	void Release();
	// Retires the published set: when Maya never claimed it, its handles in
	// Maya's process are closed here.
	void RetireSet();
	void TurnOff(const TCHAR* Why);

	luv::ipc::ServerSession& Server;
	FPair Pairs[6];
	TRefCountPtr<ID3D12Fence> UeFence;
	TRefCountPtr<ID3D12Fence> MayaFence;
	uint64 UeValue = 0;
	FIntPoint BuiltSize = FIntPoint::ZeroValue;
	uint32 BuiltPid = 0;
	uint32 BuiltAttach = 0;
	uint32 Gen = 0;
	// The published set's handles in Maya's process, and whether that Maya
	// claims the sets it uses (2.13); without claims Maya owns every handle.
	TArray<uint64> RemoteHandles;
	bool bMayaClaims = false;
	bool bOff = false;        // failed once: the CPU path for the rest of this Maya session
	uint32 OffForPid = 0;
};
