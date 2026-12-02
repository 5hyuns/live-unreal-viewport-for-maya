#include "LuvMeshSceneProxy.h"

#include "Async/ParallelFor.h"
#include "Engine/Engine.h"
#include "LuvMeshComponent.h"
#include "MaterialDomain.h"
#include "Materials/Material.h"
#include "Materials/MaterialRenderProxy.h"
#include "SceneInterface.h"
#include "SceneManagement.h"

namespace
{
// Per mesh batch of a deforming mesh, for one frame: which position buffer is
// current, which holds the previous pose, and how the shader rebuilds the
// previous positions from them.
class FLuvDeformingUserData : public FOneFrameResource
{
public:
	FGeometryCacheVertexFactoryUserData Data;
};

void PackTangents(const FLuvMeshFrameData& Frame, uint32 NumVertices, TArray<FPackedNormal>& X, TArray<FPackedNormal>& Z)
{
	X.SetNumUninitialized(int32(NumVertices));
	Z.SetNumUninitialized(int32(NumVertices));
	constexpr int32 kVerticesPerTask = 16384;
	ParallelFor(FMath::DivideAndRoundUp(int32(NumVertices), kVerticesPerTask), [&](int32 Task)
	{
		const uint32 Begin = uint32(Task) * kVerticesPerTask;
		const uint32 End = FMath::Min(NumVertices, Begin + kVerticesPerTask);
		for (uint32 V = Begin; V < End; ++V)
		{
			X[V] = FPackedNormal(Frame.TangentX[V]);
			const float Sign = GetBasisDeterminantSign(FVector(Frame.TangentX[V]), FVector(Frame.TangentY[V]), FVector(Frame.TangentZ[V]));
			Z[V] = FPackedNormal(FVector4f(Frame.TangentZ[V], Sign));
		}
	});
}
}  // namespace

FLuvMeshSceneProxy::FLuvMeshSceneProxy(ULuvMeshComponent* Component, const FLuvMeshTopologyData& Topology,
	const FLuvMeshFrameData& Frame, bool bInDeforming)
	: FPrimitiveSceneProxy(Component)
	, VertexFactory(GetScene().GetFeatureLevel(), "FLuvMeshSceneProxy")
	, DeformingFactory(GetScene().GetFeatureLevel())
	, MaterialRelevance(Component->GetMaterialRelevance(GetScene().GetFeatureLevel()))
	, bDeforming(bInDeforming)
{
	NumVertices = Topology.NumVertices;
	NumIndices = uint32(Topology.Indices.Num());

	if (bDeforming)
	{
		bAlwaysHasVelocity = true;
		InitDeforming(Topology, Frame);
	}
	else
	{
		// The static draw commands read the transform from the proxy's
		// primitive data, so a move does not rebuild them.
		bStaticElementsAlwaysUseProxyPrimitiveUniformBuffer = true;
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
	}

	IndexBuffer.Indices = Topology.Indices;
	BeginInitResource(&IndexBuffer);

	for (int32 Index = 0; Index < Topology.Sections.Num(); ++Index)
	{
		const FLuvMeshSection& In = Topology.Sections[Index];
		FSection& Section = Sections.AddDefaulted_GetRef();
		Section.Material = Component->GetMaterial(Index);
		// The deforming vertex factory compiles only for materials used with
		// geometry caches; the editor adds the usage when it is missing.
		if (!Section.Material || (bDeforming && !Section.Material->CheckMaterialUsage_Concurrent(MATUSAGE_GeometryCache)))
		{
			Section.Material = UMaterial::GetDefaultMaterial(MD_Surface);
		}
		Section.FirstIndex = In.FirstIndex;
		Section.NumTriangles = In.NumIndices / 3;
	}
}

void FLuvMeshSceneProxy::InitDeforming(const FLuvMeshTopologyData& Topology, const FLuvMeshFrameData& Frame)
{
	const uint32 V = NumVertices;
	TArray<FColor> Colors = uint32(Topology.Colors.Num()) == V ? Topology.Colors : TArray<FColor>();
	if (Colors.IsEmpty())
	{
		Colors.Init(FColor::White, int32(V));
	}
	TArray<FVector2f> UV0 = Topology.UV0;
	TSharedPtr<const FLuvMeshFrameData, ESPMode::ThreadSafe> Pose = MakeShared<FLuvMeshFrameData, ESPMode::ThreadSafe>(Frame);
	ENQUEUE_RENDER_COMMAND(LuvDeformingInit)(
		[this, V, Colors = MoveTemp(Colors), UV0 = MoveTemp(UV0), Pose](FRHICommandListImmediate& RHICmdList)
		{
			for (FGeomCacheVertexBuffer& Buffer : Positions)
			{
				Buffer.Init(int32(V * sizeof(FVector3f)));
				Buffer.InitResource(RHICmdList);
			}
			TangentXBuffer.Init(int32(V * sizeof(FPackedNormal)));
			TangentXBuffer.InitResource(RHICmdList);
			TangentZBuffer.Init(int32(V * sizeof(FPackedNormal)));
			TangentZBuffer.InitResource(RHICmdList);
			TexCoordBuffer.Init(int32(V * sizeof(FVector2f)));
			TexCoordBuffer.InitResource(RHICmdList);
			TexCoordBuffer.Update(RHICmdList, UV0);
			ColorBuffer.Init(int32(V * sizeof(FColor)));
			ColorBuffer.InitResource(RHICmdList);
			ColorBuffer.Update(RHICmdList, Colors);

			// The first pose fills both buffers: no velocity until the next one.
			WriteDeformingPose_RenderThread(RHICmdList, 0, *Pose);
			Positions[1].Update(RHICmdList, Pose->Positions);
			CurrentPositions = 0;
			bHasPreviousPose = false;

			DeformingFactory.Init(RHICmdList, &Positions[0], &Positions[1], &TangentXBuffer, &TangentZBuffer, &TexCoordBuffer,
				&ColorBuffer);
			DeformingFactory.InitResource(RHICmdList);
		});
}

void FLuvMeshSceneProxy::WriteDeformingPose_RenderThread(FRHICommandListBase& RHICmdList, int32 Buffer,
	const FLuvMeshFrameData& Frame)
{
	Positions[Buffer].Update(RHICmdList, Frame.Positions);
	TArray<FPackedNormal> X, Z;
	PackTangents(Frame, NumVertices, X, Z);
	TangentXBuffer.Update(RHICmdList, X);
	TangentZBuffer.Update(RHICmdList, Z);
}

FLuvMeshSceneProxy::~FLuvMeshSceneProxy()
{
	VertexBuffers.PositionVertexBuffer.ReleaseResource();
	VertexBuffers.StaticMeshVertexBuffer.ReleaseResource();
	VertexBuffers.ColorVertexBuffer.ReleaseResource();
	VertexFactory.ReleaseResource();
	for (FGeomCacheVertexBuffer& Buffer : Positions)
	{
		Buffer.ReleaseResource();
	}
	TangentXBuffer.ReleaseResource();
	TangentZBuffer.ReleaseResource();
	TexCoordBuffer.ReleaseResource();
	ColorBuffer.ReleaseResource();
	DeformingFactory.ReleaseResource();
	IndexBuffer.ReleaseResource();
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
	if (bDeforming)
	{
		// The new pose goes into the other buffer; the current one becomes
		// the previous pose for this engine frame.
		CurrentPositions ^= 1;
		WriteDeformingPose_RenderThread(RHICmdList, CurrentPositions, Frame);
		bHasPreviousPose = true;
		bPoseDrawn = false;
	}
	else
	{
		FPositionVertexBuffer& PositionBuffer = VertexBuffers.PositionVertexBuffer;
		if (PositionBuffer.VertexBufferRHI)
		{
			const uint32 Bytes = NumVertices * sizeof(FVector3f);
			void* Data = RHICmdList.LockBuffer(PositionBuffer.VertexBufferRHI, 0, Bytes, RLM_WriteOnly);
			FMemory::Memcpy(Data, Frame.Positions.GetData(), Bytes);
			RHICmdList.UnlockBuffer(PositionBuffer.VertexBufferRHI);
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
	if (bDeforming || NumVertices == 0)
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

void FLuvMeshSceneProxy::AddDeformingMesh(const FSceneView* View, int32 ViewIndex, const FSection& Section,
	FMaterialRenderProxy* MaterialProxy, FMeshElementCollector& Collector) const
{
	FRHICommandListBase& RHICmdList = Collector.GetRHICommandList();
	FLuvDeformingUserData& User = Collector.AllocateOneFrameResource<FLuvDeformingUserData>();
	FGeometryCacheVertexFactoryUserData& Data = User.Data;
	// The previous position is MotionBlurData * Extension + Origin + Position * Scale:
	// the other buffer in the first view family drawn after a new pose, the
	// current position after that.
	if (bHasPreviousPose && !bPoseDrawn)
	{
		bPoseDrawn = true;
		PoseFamilyFrame = View->Family->FrameNumber;
	}
	const bool bFresh = bHasPreviousPose && PoseFamilyFrame == View->Family->FrameNumber;
	Data.MeshOrigin = FVector3f::ZeroVector;
	Data.MeshExtension = FVector3f::OneVector;
	Data.MotionBlurDataOrigin = FVector3f::ZeroVector;
	Data.MotionBlurDataExtension = bFresh ? FVector3f::OneVector : FVector3f::ZeroVector;
	Data.MotionBlurPositionScale = bFresh ? 0.0f : 1.0f;
	Data.PositionBuffer = &Positions[CurrentPositions];
	Data.MotionBlurDataBuffer = &Positions[CurrentPositions ^ 1];

	FGeometryCacheVertexFactoryUniformBufferParameters Uniforms;
	Uniforms.MeshOrigin = Data.MeshOrigin;
	Uniforms.MeshExtension = Data.MeshExtension;
	Uniforms.MotionBlurDataOrigin = Data.MotionBlurDataOrigin;
	Uniforms.MotionBlurDataExtension = Data.MotionBlurDataExtension;
	Uniforms.MotionBlurPositionScale = Data.MotionBlurPositionScale;
	Data.UniformBuffer = FGeometryCacheVertexFactoryUniformBufferParametersRef::CreateUniformBufferImmediate(Uniforms, UniformBuffer_SingleFrame);
	DeformingFactory.CreateManualVertexFetchUniformBuffer(RHICmdList, Data.PositionBuffer, Data.MotionBlurDataBuffer, Data);

	FMeshBatch& Mesh = Collector.AllocateMesh();
	FMeshBatchElement& Element = Mesh.Elements[0];
	Element.IndexBuffer = &IndexBuffer;
	Element.VertexFactoryUserData = &Data;
	Mesh.VertexFactory = &DeformingFactory;
	Mesh.MaterialRenderProxy = MaterialProxy;
	Mesh.bWireframe = MaterialProxy != Section.Material->GetRenderProxy();

	bool bHasPrecomputedVolumetricLightmap = false;
	FMatrix PreviousLocalToWorld;
	int32 SingleCaptureIndex = 0;
	bool bOutputVelocity = false;
	GetScene().GetPrimitiveUniformShaderParameters_RenderThread(
		GetPrimitiveSceneInfo(), bHasPrecomputedVolumetricLightmap, PreviousLocalToWorld, SingleCaptureIndex, bOutputVelocity);
	bOutputVelocity |= AlwaysHasVelocity();
	FDynamicPrimitiveUniformBuffer& Primitive = Collector.AllocateOneFrameResource<FDynamicPrimitiveUniformBuffer>();
	Primitive.Set(RHICmdList, GetLocalToWorld(), PreviousLocalToWorld, GetBounds(), GetLocalBounds(), GetLocalBounds(), true,
		bHasPrecomputedVolumetricLightmap, bOutputVelocity, GetCustomPrimitiveData());
	Element.PrimitiveUniformBufferResource = &Primitive.UniformBuffer;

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

void FLuvMeshSceneProxy::GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily,
	uint32 VisibilityMap, FMeshElementCollector& Collector) const
{
	if (NumVertices == 0)
	{
		return;
	}
	const bool bWireframe = AllowDebugViewmodes() && ViewFamily.EngineShowFlags.Wireframe;
	if (!bWireframe && !bDeforming)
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
			if (bDeforming)
			{
				AddDeformingMesh(Views[ViewIndex], ViewIndex, Section,
					WireframeProxy ? WireframeProxy : Section.Material->GetRenderProxy(), Collector);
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
	const bool bWireframeView = AllowDebugViewmodes() && View->Family && View->Family->EngineShowFlags.Wireframe;
	Result.bStaticRelevance = !bDeforming && !bWireframeView;
	Result.bDynamicRelevance = !Result.bStaticRelevance;
	Result.bRenderInMainPass = ShouldRenderInMainPass();
	Result.bUsesLightingChannels = GetLightingChannelMask() != GetDefaultLightingChannelMask();
	Result.bRenderCustomDepth = ShouldRenderCustomDepth();
	Result.bTranslucentSelfShadow = bCastVolumetricTranslucentShadow;
	MaterialRelevance.SetPrimitiveViewRelevance(Result);
	Result.bVelocityRelevance = DrawsVelocity() && Result.bOpaque && Result.bRenderInMainPass;
	return Result;
}
