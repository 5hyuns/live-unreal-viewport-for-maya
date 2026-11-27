#include "LuvMeshSceneProxy.h"

#include "Async/ParallelFor.h"
#include "Engine/Engine.h"
#include "LuvMeshComponent.h"
#include "MaterialDomain.h"
#include "Materials/Material.h"
#include "Materials/MaterialRenderProxy.h"
#include "SceneInterface.h"
#include "SceneManagement.h"

FLuvMeshSceneProxy::FLuvMeshSceneProxy(ULuvMeshComponent* Component, const FLuvMeshTopologyData& Topology,
	const FLuvMeshFrameData& Frame)
	: FPrimitiveSceneProxy(Component)
	, VertexFactory(GetScene().GetFeatureLevel(), "FLuvMeshSceneProxy")
	, MaterialRelevance(Component->GetMaterialRelevance(GetScene().GetFeatureLevel()))
{
	NumVertices = Topology.NumVertices;
	NumIndices = uint32(Topology.Indices.Num());

	// Without colors every vertex is white, so a material that multiplies by
	// the vertex color looks the same as without it.
	const bool bUV1 = uint32(Topology.UV1.Num()) == NumVertices;
	const bool bColors = uint32(Topology.Colors.Num()) == NumVertices;
	TArray<FDynamicMeshVertex> Vertices;
	Vertices.SetNum(int32(NumVertices));
	for (uint32 V = 0; V < NumVertices; ++V)
	{
		FDynamicMeshVertex& Out = Vertices[V];
		Out.Position = Frame.Positions[V];
		Out.TextureCoordinate[0] = Topology.UV0[V];
		Out.TextureCoordinate[1] = bUV1 ? Topology.UV1[V] : Topology.UV0[V];
		Out.SetTangents(Frame.TangentX[V], Frame.TangentY[V], Frame.TangentZ[V]);
		Out.Color = bColors ? Topology.Colors[V] : FColor::White;
	}
	VertexBuffers.InitFromDynamicVertex(&VertexFactory, Vertices, bUV1 ? 2 : 1);

	IndexBuffer.Indices = Topology.Indices;
	BeginInitResource(&IndexBuffer);

	for (int32 Index = 0; Index < Topology.Sections.Num(); ++Index)
	{
		const FLuvMeshSection& In = Topology.Sections[Index];
		FSection& Section = Sections.AddDefaulted_GetRef();
		Section.Material = Component->GetMaterial(Index);
		if (!Section.Material)
		{
			Section.Material = UMaterial::GetDefaultMaterial(MD_Surface);
		}
		Section.FirstIndex = In.FirstIndex;
		Section.NumTriangles = In.NumIndices / 3;
	}
}

FLuvMeshSceneProxy::~FLuvMeshSceneProxy()
{
	VertexBuffers.PositionVertexBuffer.ReleaseResource();
	VertexBuffers.StaticMeshVertexBuffer.ReleaseResource();
	VertexBuffers.ColorVertexBuffer.ReleaseResource();
	IndexBuffer.ReleaseResource();
	VertexFactory.ReleaseResource();
}

SIZE_T FLuvMeshSceneProxy::GetTypeHash() const
{
	static size_t UniquePointer;
	return reinterpret_cast<size_t>(&UniquePointer);
}

void FLuvMeshSceneProxy::UpdateFrame_RenderThread(FRHICommandListBase& RHICmdList, const FLuvMeshFrameData& Frame)
{
	if (uint32(Frame.Positions.Num()) != NumVertices || NumVertices == 0)
	{
		return;
	}
	FPositionVertexBuffer& Positions = VertexBuffers.PositionVertexBuffer;
	if (Positions.VertexBufferRHI)
	{
		const uint32 Bytes = NumVertices * sizeof(FVector3f);
		void* Data = RHICmdList.LockBuffer(Positions.VertexBufferRHI, 0, Bytes, RLM_WriteOnly);
		FMemory::Memcpy(Data, Frame.Positions.GetData(), Bytes);
		RHICmdList.UnlockBuffer(Positions.VertexBufferRHI);
	}

	// Packing the tangents is per vertex, so it is split over several threads.
	FStaticMeshVertexBuffer& Tangents = VertexBuffers.StaticMeshVertexBuffer;
	constexpr int32 kVerticesPerTask = 16384;
	ParallelFor(FMath::DivideAndRoundUp(int32(NumVertices), kVerticesPerTask), [&](int32 Task)
	{
		const uint32 Begin = uint32(Task) * kVerticesPerTask;
		const uint32 End = FMath::Min(NumVertices, Begin + kVerticesPerTask);
		for (uint32 V = Begin; V < End; ++V)
		{
			Tangents.SetVertexTangents(V, Frame.TangentX[V], Frame.TangentY[V], Frame.TangentZ[V]);
		}
	});
	if (Tangents.TangentsVertexBuffer.VertexBufferRHI)
	{
		const uint32 Bytes = uint32(Tangents.GetTangentSize());
		void* Data = RHICmdList.LockBuffer(Tangents.TangentsVertexBuffer.VertexBufferRHI, 0, Bytes, RLM_WriteOnly);
		FMemory::Memcpy(Data, Tangents.GetTangentData(), Bytes);
		RHICmdList.UnlockBuffer(Tangents.TangentsVertexBuffer.VertexBufferRHI);
	}

	if (uint32(Frame.Indices.Num()) == NumIndices && NumIndices > 0 && IndexBuffer.IndexBufferRHI)
	{
		IndexBuffer.Indices = Frame.Indices;
		const uint32 Bytes = NumIndices * sizeof(uint32);
		void* Data = RHICmdList.LockBuffer(IndexBuffer.IndexBufferRHI, 0, Bytes, RLM_WriteOnly);
		FMemory::Memcpy(Data, Frame.Indices.GetData(), Bytes);
		RHICmdList.UnlockBuffer(IndexBuffer.IndexBufferRHI);
	}
}

void FLuvMeshSceneProxy::DrawStaticElements(FStaticPrimitiveDrawInterface* PDI)
{
	if (NumVertices == 0)
	{
		return;
	}
	for (int32 Index = 0; Index < Sections.Num(); ++Index)
	{
		const FSection& Section = Sections[Index];
		if (Section.NumTriangles == 0 || !Section.Material)
		{
			continue;
		}
		FMeshBatch Mesh;
		FMeshBatchElement& Element = Mesh.Elements[0];
		Element.IndexBuffer = &IndexBuffer;
		Element.FirstIndex = Section.FirstIndex;
		Element.NumPrimitives = Section.NumTriangles;
		Element.MinVertexIndex = 0;
		Element.MaxVertexIndex = NumVertices - 1;
		Mesh.VertexFactory = &VertexFactory;
		Mesh.MaterialRenderProxy = Section.Material->GetRenderProxy();
		Mesh.SegmentIndex = uint8(FMath::Min(Index, 255));
		Mesh.MeshIdInPrimitive = uint16(Index);
		Mesh.ReverseCulling = IsLocalToWorldDeterminantNegative();
		Mesh.Type = PT_TriangleList;
		Mesh.DepthPriorityGroup = SDPG_World;
		Mesh.LODIndex = 0;
		PDI->DrawMesh(Mesh, FLT_MAX);
	}
}

void FLuvMeshSceneProxy::GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily,
	uint32 VisibilityMap, FMeshElementCollector& Collector) const
{
	if (NumVertices == 0)
	{
		return;
	}
	const bool bWireframe = AllowDebugViewmodes() && ViewFamily.EngineShowFlags.Wireframe;
	if (!bWireframe)
	{
		return;  // drawn through DrawStaticElements
	}
	FMaterialRenderProxy* WireframeProxy = nullptr;
	if (bWireframe && GEngine && GEngine->WireframeMaterial)
	{
		WireframeProxy = new FColoredMaterialRenderProxy(GEngine->WireframeMaterial->GetRenderProxy(), FLinearColor(0.0f, 0.5f, 1.0f));
		Collector.RegisterOneFrameMaterialProxy(WireframeProxy);
	}

	for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ++ViewIndex)
	{
		if (!(VisibilityMap & (1u << ViewIndex)))
		{
			continue;
		}
		for (const FSection& Section : Sections)
		{
			if (Section.NumTriangles == 0 || !Section.Material)
			{
				continue;
			}
			FMeshBatch& Mesh = Collector.AllocateMesh();
			FMeshBatchElement& Element = Mesh.Elements[0];
			Element.IndexBuffer = &IndexBuffer;
			Mesh.bWireframe = WireframeProxy != nullptr;
			Mesh.VertexFactory = &VertexFactory;
			Mesh.MaterialRenderProxy = WireframeProxy ? WireframeProxy : Section.Material->GetRenderProxy();

			bool bHasPrecomputedVolumetricLightmap = false;
			FMatrix PreviousLocalToWorld;
			int32 SingleCaptureIndex = 0;
			bool bOutputVelocity = false;
			GetScene().GetPrimitiveUniformShaderParameters_RenderThread(
				GetPrimitiveSceneInfo(), bHasPrecomputedVolumetricLightmap, PreviousLocalToWorld, SingleCaptureIndex, bOutputVelocity);
			bOutputVelocity |= AlwaysHasVelocity();
			FDynamicPrimitiveUniformBuffer& Uniforms = Collector.AllocateOneFrameResource<FDynamicPrimitiveUniformBuffer>();
			Uniforms.Set(Collector.GetRHICommandList(), GetLocalToWorld(), PreviousLocalToWorld, GetBounds(), GetLocalBounds(),
				GetLocalBounds(), true, bHasPrecomputedVolumetricLightmap, bOutputVelocity, GetCustomPrimitiveData());
			Element.PrimitiveUniformBufferResource = &Uniforms.UniformBuffer;

			Element.FirstIndex = Section.FirstIndex;
			Element.NumPrimitives = Section.NumTriangles;
			Element.MinVertexIndex = 0;
			Element.MaxVertexIndex = NumVertices - 1;
			Mesh.ReverseCulling = IsLocalToWorldDeterminantNegative();
			Mesh.Type = PT_TriangleList;
			Mesh.DepthPriorityGroup = SDPG_World;
			Mesh.bCanApplyViewModeOverrides = false;
			Collector.AddMesh(ViewIndex, Mesh);
		}
	}
}

FPrimitiveViewRelevance FLuvMeshSceneProxy::GetViewRelevance(const FSceneView* View) const
{
	FPrimitiveViewRelevance Result;
	Result.bDrawRelevance = IsShown(View);
	Result.bShadowRelevance = IsShadowCast(View);
	// Cached draw commands: the vertex buffers are rewritten in place, so a
	// new pose needs no new commands. Wireframe goes through the dynamic path.
	const bool bWireframeView = AllowDebugViewmodes() && View->Family && View->Family->EngineShowFlags.Wireframe;
	Result.bStaticRelevance = !bWireframeView;
	Result.bDynamicRelevance = !Result.bStaticRelevance;
	Result.bRenderInMainPass = ShouldRenderInMainPass();
	Result.bUsesLightingChannels = GetLightingChannelMask() != GetDefaultLightingChannelMask();
	Result.bRenderCustomDepth = ShouldRenderCustomDepth();
	Result.bTranslucentSelfShadow = bCastVolumetricTranslucentShadow;
	MaterialRelevance.SetPrimitiveViewRelevance(Result);
	Result.bVelocityRelevance = DrawsVelocity() && Result.bOpaque && Result.bRenderInMainPass;
	return Result;
}
