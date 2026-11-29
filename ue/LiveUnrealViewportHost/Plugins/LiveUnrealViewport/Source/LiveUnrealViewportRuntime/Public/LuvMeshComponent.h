// ULuvMeshComponent - a mesh streamed from Maya: topology once, then
// positions and normals every frame.
//
// A new topology rebuilds the render resources. A frame for the current
// topology overwrites positions and tangents (and indices, when the
// triangles changed) in place on the render thread, without reallocating.
// The first frame whose vertices differ from the one before makes the mesh
// a deforming one (render resources built once more, with velocity; see
// FLuvMeshSceneProxy).
//
// Collision (Maya's luvCollision, off by default): the triangles are cooked
// into a complex-as-simple body when the first frame of a topology arrives;
// later frames rebuild it at most once per second (the component ticks only
// while a rebuild is waiting). The cook runs on a worker thread
// (luv.CollisionCookAsync, default 1); the body in use keeps answering until
// the new one is done and swapped in, and one cook runs at a time.
#pragma once

#include "Components/MeshComponent.h"
#include "CoreMinimal.h"
#include "Interfaces/Interface_CollisionDataProvider.h"
#include "LuvMeshData.h"

#include "LuvMeshComponent.generated.h"

UCLASS(ClassGroup = Rendering, Transient, NotBlueprintable)
class LIVEUNREALVIEWPORTRUNTIME_API ULuvMeshComponent : public UMeshComponent, public IInterface_CollisionDataProvider
{
	GENERATED_BODY()

public:
	ULuvMeshComponent();

	// Replaces the topology. The mesh shows again with the next frame.
	void SetTopology(FLuvMeshTopologyData&& InTopology);

	// Returns false (and keeps the old frame) when the frame does not belong
	// to the current topology: no topology yet, another hash or vertex count,
	// or an index array of another length.
	bool ApplyFrame(FLuvMeshFrameData&& InFrame);

	bool HasTopology() const { return Topology.NumVertices > 0 || Topology.Hash != 0; }
	uint64 GetTopologyHash() const { return Topology.Hash; }
	const FLuvMeshTopologyData& GetTopology() const { return Topology; }
	const FLuvMeshFrameData* GetFrame() const { return Frame.Get(); }

	// Material slot id of each section (one material element per section).
	int32 GetNumSections() const { return Topology.Sections.Num(); }
	uint64 GetSectionSlot(int32 Index) const;

	// True once a frame moved the vertices themselves (a deformer, not only
	// the transform): drawn with per-vertex velocity. A new topology clears it.
	bool IsDeforming() const { return bDeforming; }

	// How often the render resources were built from scratch (tests).
	int32 GetRenderRebuildCount() const { return RenderRebuildCount; }

	// Turns collision on (built from the current frame) or off.
	void SetMayaCollision(bool bEnable);
	bool HasMayaCollision() const { return bMayaCollision; }
	// How often the collision was cooked (tests).
	int32 GetCollisionCookCount() const { return CollisionCookCount; }
	// True while a collision cook runs on a worker thread.
	bool IsCollisionCooking() const { return CookingBody != nullptr; }

	// IInterface_CollisionDataProvider
	virtual bool GetPhysicsTriMeshData(FTriMeshCollisionData* CollisionData, bool InUseAllTriData) override;
	virtual bool ContainsPhysicsTriMeshData(bool InUseAllTriData) const override;
	virtual bool WantsNegXTriMesh() override { return false; }

	// UActorComponent
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	// UPrimitiveComponent
	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
	virtual int32 GetNumMaterials() const override;
	virtual UMaterialInterface* GetMaterial(int32 ElementIndex) const override;
	virtual UBodySetup* GetBodySetup() override { return bMayaCollision ? CollisionBody.Get() : nullptr; }

protected:
	virtual void OnUpdateTransform(EUpdateTransformFlags UpdateTransformFlags, ETeleportType Teleport) override;

private:
	void CookCollision();
	void FinishCollisionCook(bool bSuccess, UBodySetup* Body);
	UBodySetup* NewCollisionBody();
	void UseCollisionBody(UBodySetup* Body);
	// After a new frame: cook now when due, else wait for the tick.
	void CollisionAfterFrame();

	UPROPERTY(Transient)
	TObjectPtr<UBodySetup> CollisionBody;
	UPROPERTY(Transient)
	TObjectPtr<UBodySetup> CookingBody;  // being cooked on a worker thread
	bool bMayaCollision = false;
	bool bCollisionPending = false;
	uint64 CookedTopologyHash = 0;
	double LastCookSeconds = -1.0e9;
	int32 CollisionCookCount = 0;

	FLuvMeshTopologyData Topology;
	TSharedPtr<const FLuvMeshFrameData, ESPMode::ThreadSafe> Frame;
	FBox3f Bounds = FBox3f(ForceInit);
	uint32 ProxyVertexCount = 0;
	bool bDeforming = false;
	bool bProxyMirrored = false;  // the transform the proxy was made with flips the winding
	int32 RenderRebuildCount = 0;
};
