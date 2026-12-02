// FLuvMeshSceneProxy - render-thread side of ULuvMeshComponent.
//
// One vertex factory and one index buffer for the whole mesh; each section
// is a range of the index buffer with its own material.
//
// A rigid mesh (its vertices do not move: a prop, or a shape that only its
// transform moves) is drawn through the static path: the engine caches the
// draw commands, and a new frame only rewrites the vertex buffers in place,
// so many meshes cost little per frame.
//
// A deforming mesh (skinned, blend shapes, any deformer) uses the engine's
// geometry cache vertex factory, which takes the previous positions as a
// second stream, so each vertex has its own velocity and the mesh gets
// motion blur as a skeletal mesh does. Two position buffers take turns: a
// new pose goes into one, the other holds the pose before it. The velocity
// counts for the first view family rendered after the new pose only (its
// history holds the pose before); later families, such as further passes
// of the same engine frame, see the previous positions equal the current
// ones. Its materials need the "Used with Geometry Cache" usage (the editor
// adds it when missing). It has one UV set (UV0 also stands for UV1).
//
// The wireframe view mode goes through the dynamic path.
#pragma once

#include "CoreMinimal.h"
#include "DynamicMeshBuilder.h"
#include "GeometryCacheSceneProxy.h"
#include "LocalVertexFactory.h"
#include "LuvMeshData.h"
#include "Materials/MaterialRelevance.h"
#include "PrimitiveSceneProxy.h"
#include "StaticMeshResources.h"

class ULuvMeshComponent;
class UMaterialInterface;

class FLuvMeshSceneProxy final : public FPrimitiveSceneProxy
{
public:
	FLuvMeshSceneProxy(ULuvMeshComponent* Component, const FLuvMeshTopologyData& Topology, const FLuvMeshFrameData& Frame,
		bool bDeforming);
	virtual ~FLuvMeshSceneProxy() override;

	// Overwrites positions, tangents and (when the frame has them) indices.
	void UpdateFrame_RenderThread(FRHICommandListBase& RHICmdList, const FLuvMeshFrameData& Frame);

	bool IsDeforming() const { return bDeforming; }

	// FPrimitiveSceneProxy
	virtual SIZE_T GetTypeHash() const override;
	virtual void DrawStaticElements(FStaticPrimitiveDrawInterface* PDI) override;
	virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily,
		uint32 VisibilityMap, FMeshElementCollector& Collector) const override;
	virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override;
	virtual bool CanBeOccluded() const override { return !MaterialRelevance.bDisableDepthTest; }
	virtual uint32 GetMemoryFootprint() const override { return sizeof(*this) + GetAllocatedSize(); }

private:
	struct FSection
	{
		UMaterialInterface* Material = nullptr;
		uint32 FirstIndex = 0;
		uint32 NumTriangles = 0;
	};

	void InitDeforming(const FLuvMeshTopologyData& Topology, const FLuvMeshFrameData& Frame);
	void WriteDeformingPose_RenderThread(FRHICommandListBase& RHICmdList, int32 Buffer, const FLuvMeshFrameData& Frame);
	void AddDeformingMesh(const FSceneView* View, int32 ViewIndex, const FSection& Section,
		FMaterialRenderProxy* MaterialProxy, FMeshElementCollector& Collector) const;

	// Rigid meshes
	FStaticMeshVertexBuffers VertexBuffers;
	FLocalVertexFactory VertexFactory;
	// Deforming meshes
	FGeomCacheVertexBuffer Positions[2];
	FGeomCacheTangentBuffer TangentXBuffer;
	FGeomCacheTangentBuffer TangentZBuffer;
	FGeomCacheVertexBuffer TexCoordBuffer;
	FGeomCacheColorBuffer ColorBuffer;
	FGeomCacheVertexFactory DeformingFactory;
	int32 CurrentPositions = 0;
	bool bHasPreviousPose = false;
	// The view family that drew the newest pose first: it alone gets velocity.
	mutable bool bPoseDrawn = false;
	mutable uint32 PoseFamilyFrame = 0;

	FDynamicMeshIndexBuffer32 IndexBuffer;
	TArray<FSection> Sections;
	FMaterialRelevance MaterialRelevance;
	uint32 NumVertices = 0;
	uint32 NumIndices = 0;
	bool bDeforming = false;
};
