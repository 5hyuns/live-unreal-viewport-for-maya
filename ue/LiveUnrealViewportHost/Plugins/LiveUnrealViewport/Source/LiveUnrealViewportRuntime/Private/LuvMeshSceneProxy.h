// FLuvMeshSceneProxy - render-thread side of ULuvMeshComponent.
//
// One vertex factory and one index buffer for the whole mesh; each section
// is a range of the index buffer with its own material. Drawn through the
// static path: the engine caches the draw commands, and a new pose only
// rewrites the vertex buffers in place, so many meshes cost little per
// frame. The wireframe view mode goes through the dynamic path.
#pragma once

#include "CoreMinimal.h"
#include "DynamicMeshBuilder.h"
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
	FLuvMeshSceneProxy(ULuvMeshComponent* Component, const FLuvMeshTopologyData& Topology, const FLuvMeshFrameData& Frame);
	virtual ~FLuvMeshSceneProxy() override;

	// Overwrites positions, tangents and (when the frame has them) indices.
	void UpdateFrame_RenderThread(FRHICommandListBase& RHICmdList, const FLuvMeshFrameData& Frame);

	uint32 GetNumVertices() const { return NumVertices; }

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

	FStaticMeshVertexBuffers VertexBuffers;
	FDynamicMeshIndexBuffer32 IndexBuffer;
	FLocalVertexFactory VertexFactory;
	TArray<FSection> Sections;
	FMaterialRelevance MaterialRelevance;
	uint32 NumVertices = 0;
	uint32 NumIndices = 0;
};
