#include "LuvMeshComponent.h"

#include "Engine/CollisionProfile.h"
#include "LuvMeshSceneProxy.h"
#include "MaterialDomain.h"
#include "Materials/Material.h"
#include "HAL/IConsoleManager.h"
#include "PhysicsEngine/BodySetup.h"
#include "RenderingThread.h"

DEFINE_LOG_CATEGORY_STATIC(LogLuvMesh, Log, All);

namespace
{
constexpr double kCollisionInterval = 1.0;  // seconds between rebuilds for moving vertices

TAutoConsoleVariable<int32> CVarCollisionCookAsync(TEXT("luv.CollisionCookAsync"), 1,
	TEXT("1: Maya meshes with collision cook it on a worker thread and swap the new body in when it is done, so the ")
	TEXT("editor does not stall (the old body answers until then). 0: cook on the game thread, ready at once."),
	ECVF_Default);
}

ULuvMeshComponent::ULuvMeshComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
	bTickInEditor = true;
	SetMobility(EComponentMobility::Movable);
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	bUseAsOccluder = false;
}

uint64 ULuvMeshComponent::GetSectionSlot(int32 Index) const
{
	return Topology.Sections.IsValidIndex(Index) ? Topology.Sections[Index].SlotId : 0;
}

void ULuvMeshComponent::SetTopology(FLuvMeshTopologyData&& InTopology)
{
	Topology = MoveTemp(InTopology);
	Frame.Reset();
	bDeforming = false;
	Bounds = Topology.LocalBounds;
	ProxyVertexCount = 0;
	MarkRenderStateDirty();  // nothing is drawn until the first frame
	UpdateBounds();
}

bool ULuvMeshComponent::ApplyFrame(FLuvMeshFrameData&& InFrame)
{
	if (!HasTopology() || InFrame.Hash != Topology.Hash || uint32(InFrame.Positions.Num()) != Topology.NumVertices)
	{
		return false;
	}
	if (InFrame.Indices.Num() != 0 && InFrame.Indices.Num() != Topology.Indices.Num())
	{
		return false;
	}
	if (InFrame.Indices.Num() != 0)
	{
		Topology.Indices = InFrame.Indices;  // a rebuilt proxy uses the newest triangles
	}

	// Vertices that move on their own (not only with the transform) make the
	// mesh a deforming one, drawn with per-vertex velocity from now on.
	const bool bBecameDeforming = !bDeforming && Frame && Frame->Positions.Num() == InFrame.Positions.Num()
		&& FMemory::Memcmp(Frame->Positions.GetData(), InFrame.Positions.GetData(), InFrame.Positions.Num() * sizeof(FVector3f)) != 0;
	bDeforming |= bBecameDeforming;
	const bool bBoundsChanged = !InFrame.LocalBounds.Equals(Bounds, 0.01f);
	Bounds = InFrame.LocalBounds;
	TSharedPtr<const FLuvMeshFrameData, ESPMode::ThreadSafe> Shared = MakeShared<FLuvMeshFrameData, ESPMode::ThreadSafe>(MoveTemp(InFrame));
	Frame = Shared;

	FLuvMeshSceneProxy* Proxy = static_cast<FLuvMeshSceneProxy*>(SceneProxy);
	if (Proxy && ProxyVertexCount == Topology.NumVertices && Proxy->IsDeforming() == bDeforming)
	{
		ENQUEUE_RENDER_COMMAND(LuvMeshFrame)(
			[Proxy, Shared](FRHICommandListImmediate& RHICmdList) { Proxy->UpdateFrame_RenderThread(RHICmdList, *Shared); });
	}
	else
	{
		MarkRenderStateDirty();
	}
	if (bBoundsChanged)
	{
		UpdateBounds();
		MarkRenderTransformDirty();
	}
	CollisionAfterFrame();
	return true;
}

void ULuvMeshComponent::SetMayaCollision(bool bEnable)
{
	if (bEnable == bMayaCollision)
	{
		return;
	}
	bMayaCollision = bEnable;
	if (bEnable)
	{
		SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		CookedTopologyHash = 0;  // cook with the current frame
		LastCookSeconds = -1.0e9;
		CollisionAfterFrame();
	}
	else
	{
		bCollisionPending = false;
		if (CookingBody)
		{
			CookingBody->AbortPhysicsMeshAsyncCreation();
			CookingBody = nullptr;
		}
		SetComponentTickEnabled(false);
		SetCollisionEnabled(ECollisionEnabled::NoCollision);
		RecreatePhysicsState();
	}
}

void ULuvMeshComponent::CollisionAfterFrame()
{
	if (!bMayaCollision || !Frame)
	{
		return;
	}
	const bool bNewTopology = CookedTopologyHash != Topology.Hash;
	if (!CookingBody && (bNewTopology || FPlatformTime::Seconds() - LastCookSeconds >= kCollisionInterval))
	{
		CookCollision();
		return;
	}
	bCollisionPending = true;
	SetComponentTickEnabled(true);
}

void ULuvMeshComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (bCollisionPending && !CookingBody
		&& (CookedTopologyHash != Topology.Hash || FPlatformTime::Seconds() - LastCookSeconds >= kCollisionInterval))
	{
		CookCollision();
	}
}

UBodySetup* ULuvMeshComponent::NewCollisionBody()
{
	UBodySetup* Body = NewObject<UBodySetup>(this, NAME_None, RF_Transient);
	Body->bGenerateMirroredCollision = false;
	Body->bDoubleSidedGeometry = true;
	Body->CollisionTraceFlag = CTF_UseComplexAsSimple;
	// A new id each time, so no cooked data of an older shape is reused.
	Body->BodySetupGuid = FGuid::NewGuid();
	Body->bHasCookedCollisionData = true;
	return Body;
}

void ULuvMeshComponent::UseCollisionBody(UBodySetup* Body)
{
	CollisionBody = Body;
	SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	RecreatePhysicsState();
	++CollisionCookCount;
}

void ULuvMeshComponent::CookCollision()
{
	bCollisionPending = false;
	SetComponentTickEnabled(false);
	CookedTopologyHash = Topology.Hash;
	LastCookSeconds = FPlatformTime::Seconds();
	// The cook takes the triangles (GetPhysicsTriMeshData) right here, on
	// the game thread; later frames do not change what it builds.
	UBodySetup* Body = NewCollisionBody();
	if (CVarCollisionCookAsync.GetValueOnGameThread() != 0)
	{
		CookingBody = Body;
		Body->CreatePhysicsMeshesAsync(
			FOnAsyncPhysicsCookFinished::CreateUObject(this, &ULuvMeshComponent::FinishCollisionCook, Body));
		return;
	}
	Body->CreatePhysicsMeshes();
	UseCollisionBody(Body);
}

void ULuvMeshComponent::FinishCollisionCook(bool bSuccess, UBodySetup* Body)
{
	if (Body != CookingBody)
	{
		return;  // collision was turned off meanwhile
	}
	CookingBody = nullptr;
	if (bSuccess && bMayaCollision)
	{
		UseCollisionBody(Body);
	}
	if (bCollisionPending)
	{
		SetComponentTickEnabled(true);  // a newer frame waits for its cook
	}
}

bool ULuvMeshComponent::GetPhysicsTriMeshData(FTriMeshCollisionData* CollisionData, bool InUseAllTriData)
{
	if (!ContainsPhysicsTriMeshData(InUseAllTriData))
	{
		return false;
	}
	CollisionData->Vertices = Frame->Positions;
	const TArray<uint32>& Indices = Topology.Indices;
	CollisionData->Indices.Reserve(Indices.Num() / 3);
	for (int32 I = 0; I + 2 < Indices.Num(); I += 3)
	{
		FTriIndices& T = CollisionData->Indices.AddDefaulted_GetRef();
		T.v0 = Indices[I];
		T.v1 = Indices[I + 1];
		T.v2 = Indices[I + 2];
	}
	CollisionData->MaterialIndices.Init(0, CollisionData->Indices.Num());
	CollisionData->bFlipNormals = true;
	CollisionData->bDeformableMesh = true;
	CollisionData->bFastCook = true;
	return true;
}

bool ULuvMeshComponent::ContainsPhysicsTriMeshData(bool InUseAllTriData) const
{
	return bMayaCollision && Frame && Frame->Positions.Num() > 0 && Topology.Indices.Num() >= 3;
}

// A move keeps the proxy's cached draw commands; their face winding was taken
// from the transform the proxy was made with, so a transform that mirrors the
// mesh the other way makes a new proxy.
void ULuvMeshComponent::OnUpdateTransform(EUpdateTransformFlags UpdateTransformFlags, ETeleportType Teleport)
{
	Super::OnUpdateTransform(UpdateTransformFlags, Teleport);
	if (SceneProxy && (GetComponentTransform().GetDeterminant() < 0.0f) != bProxyMirrored)
	{
		MarkRenderStateDirty();
	}
}

FPrimitiveSceneProxy* ULuvMeshComponent::CreateSceneProxy()
{
	ProxyVertexCount = 0;
	if (!Frame || Topology.NumVertices == 0 || Topology.Indices.Num() == 0)
	{
		return nullptr;
	}
	ProxyVertexCount = Topology.NumVertices;
	bProxyMirrored = GetComponentTransform().GetDeterminant() < 0.0f;
	++RenderRebuildCount;
	UE_LOG(LogLuvMesh, Log, TEXT("%s: render buffers created (%u vertices, %d indices, build %d%s)"), *GetName(),
		Topology.NumVertices, Topology.Indices.Num(), RenderRebuildCount, bDeforming ? TEXT(", deforming") : TEXT(""));
	return new FLuvMeshSceneProxy(this, Topology, *Frame, bDeforming);
}

FBoxSphereBounds ULuvMeshComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	if (!Bounds.IsValid)
	{
		return FBoxSphereBounds(LocalToWorld.GetLocation(), FVector::ZeroVector, 0.0);
	}
	return FBoxSphereBounds(FBox(Bounds)).TransformBy(LocalToWorld);
}

int32 ULuvMeshComponent::GetNumMaterials() const
{
	return FMath::Max(Topology.Sections.Num(), OverrideMaterials.Num());
}

UMaterialInterface* ULuvMeshComponent::GetMaterial(int32 ElementIndex) const
{
	UMaterialInterface* Material = Super::GetMaterial(ElementIndex);
	return Material ? Material : UMaterial::GetDefaultMaterial(MD_Surface);
}
