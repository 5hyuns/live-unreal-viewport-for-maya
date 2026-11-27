// Automation tests for FLuvSceneReplica (records are built here and applied
// directly, no IPC). Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.Replica" -testexit="Automation Test Queue Empty"
#include <vector>

#include "Components/SceneComponent.h"
#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "LiveUnrealViewportRoot.h"
#include "LuvMeshComponent.h"
#include "LuvProtocolInclude.h"
#include "LuvSceneReplica.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/AutomationTest.h"
#include "UObject/Package.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

using namespace luv::protocol;

namespace
{
UWorld* EditorWorld()
{
	return GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
}

// Builds one request block in memory.
struct FRequestBuilder
{
	std::vector<std::byte> Block = std::vector<std::byte>(1 << 16);
	RecordWriter Writer = beginRequest(Block.data(), uint32(Block.size()));

	FRequestBuilder& Node(uint64 Id, uint64 Parent, NodeKind Kind, const char* Name, uint32 Flags = 0)
	{
		NodeUpsertRecord* R = Writer.begin<NodeUpsertRecord>();
		if (R)
		{
			R->id = Id;
			R->parentId = Parent;
			R->kind = uint32(Kind);
			R->flags = Flags;
			R->name = Writer.appendString(Name);
		}
		Writer.end(R);
		return *this;
	}

	// Maya world matrix with only a translation.
	FRequestBuilder& Xform(uint64 Id, const FVector& MayaTranslation, bool bVisible = true)
	{
		TransformRecord* R = Writer.begin<TransformRecord>();
		if (R)
		{
			R->id = Id;
			for (int32 I = 0; I < 4; ++I)
			{
				R->world.m[I][I] = 1.0;
			}
			R->world.m[3][0] = MayaTranslation.X;
			R->world.m[3][1] = MayaTranslation.Y;
			R->world.m[3][2] = MayaTranslation.Z;
			R->visible = bVisible ? 1u : 0u;
		}
		Writer.end(R);
		return *this;
	}

	// A quad (4 vertices, 2 triangles): one section (slot 5), or one
	// triangle per section when two slots are given.
	FRequestBuilder& QuadTopology(uint64 Id, uint64 Hash, uint64 SlotA = 0, uint64 SlotB = 0)
	{
		MeshTopologyRecord* R = Writer.begin<MeshTopologyRecord>();
		if (R)
		{
			R->id = Id;
			R->topologyHash = Hash;
			R->vertexCount = 4;
			R->indexCount = 6;
			if (SlotA && SlotB)
			{
				const MeshSection Sections[2] = {{SlotA, 0, 3}, {SlotB, 3, 3}};
				R->sections = Writer.appendArray(Sections, 2);
			}
			else
			{
				const MeshSection Section{5, 0, 6};
				R->sections = Writer.appendArray(&Section, 1);
			}
			const uint32 Indices[6] = {0, 1, 2, 2, 1, 3};
			R->indices = Writer.appendArray(Indices, 6);
			const float UV[8] = {0, 0, 1, 0, 0, 1, 1, 1};
			R->uv0 = Writer.appendArray(UV, 8);
			R->bboxMax[0] = R->bboxMax[2] = 1.0f;
		}
		Writer.end(R);
		return *this;
	}

	FRequestBuilder& QuadFrame(uint64 Id, uint64 Hash, uint32 VertexCount = 4, float Lift = 0.0f)
	{
		MeshFrameRecord* R = Writer.begin<MeshFrameRecord>();
		if (R)
		{
			R->id = Id;
			R->topologyHash = Hash;
			R->vertexCount = VertexCount;
			std::vector<float> P(VertexCount * 3, 0.0f), N(VertexCount * 3, 0.0f);
			for (uint32 V = 0; V < VertexCount; ++V)
			{
				P[V * 3] = float(V & 1);
				P[V * 3 + 1] = Lift;
				P[V * 3 + 2] = float(V >> 1);
				N[V * 3 + 1] = 1.0f;
			}
			R->positions = Writer.appendArray(P.data(), uint32(P.size()));
			R->normals = Writer.appendArray(N.data(), uint32(N.size()));
		}
		Writer.end(R);
		return *this;
	}

	// A slot with the default material and a base color.
	FRequestBuilder& Slot(uint64 SlotId, const FLinearColor& Color)
	{
		MaterialSlotRecord* R = Writer.begin<MaterialSlotRecord>();
		if (R)
		{
			R->slotId = SlotId;
			R->baseColor[0] = Color.R;
			R->baseColor[1] = Color.G;
			R->baseColor[2] = Color.B;
			R->baseColor[3] = Color.A;
		}
		Writer.end(R);
		return *this;
	}

	// A slot naming a UE material, with parameters.
	FRequestBuilder& SlotPath(uint64 SlotId, const char* Path, std::initializer_list<Param> Params)
	{
		MaterialSlotRecord* R = Writer.begin<MaterialSlotRecord>();
		if (R)
		{
			R->slotId = SlotId;
			R->materialPath = Writer.appendString(Path);
			R->params = appendParams(Writer, std::span<const Param>(Params.begin(), Params.size()));
		}
		Writer.end(R);
		return *this;
	}

	// A slot whose parameter list runs past its record.
	FRequestBuilder& BadSlot(uint64 SlotId)
	{
		MaterialSlotRecord* R = Writer.begin<MaterialSlotRecord>();
		if (R)
		{
			R->slotId = SlotId;
			R->params = ArrayRef{8, 1000};
		}
		Writer.end(R);
		return *this;
	}

	FRequestBuilder& RemoveNode(uint64 Id)
	{
		NodeRemoveRecord* R = Writer.begin<NodeRemoveRecord>();
		if (R)
		{
			R->id = Id;
		}
		Writer.end(R);
		return *this;
	}

	void ApplyTo(FLuvSceneReplica& Replica, FLuvSceneReplica::FApplyResult& Out, uint32 Flags = 0)
	{
		check(finishRequest(Writer, 1, Flags));
		Replica.Apply(EditorWorld(), Block.data(), Writer.used(), LuvCoords::EMayaUp::Y, Out);
	}
};
}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvReplicaTransformTest, "LiveUnrealViewport.Replica.Transforms", LUV_TEST_FLAGS)
bool FLuvReplicaTransformTest::RunTest(const FString& Parameters)
{
	if (!TestNotNull(TEXT("editor world"), EditorWorld()))
	{
		return false;
	}
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FRequestBuilder()
		.Node(1, 0, NodeKind::Transform, "group|body")
		.Node(2, 1, NodeKind::Mesh, "bodyShape")
		.Xform(1, FVector(10.0, 20.0, 30.0))
		.ApplyTo(Replica, Out, kRequestFullSync);

	TestEqual(TEXT("node count"), Replica.NumNodes(), 2);
	TestEqual(TEXT("unknown ids"), Out.UnknownIds, 0);
	USceneComponent* Group = Replica.FindComponent(1);
	USceneComponent* Shape = Replica.FindComponent(2);
	if (!TestNotNull(TEXT("transform component"), Group) || !TestNotNull(TEXT("mesh component"), Shape))
	{
		Replica.Clear();
		return false;
	}
	TestTrue(TEXT("mesh node is a ULuvMeshComponent"), Shape->IsA<ULuvMeshComponent>());
	TestTrue(TEXT("mesh attached to its transform"), Shape->GetAttachParent() == Group);
	TestEqual(TEXT("Maya name kept as sent"), Replica.FindMayaName(1), FString(TEXT("group|body")));
	TestEqual(TEXT("unknown id has no Maya name"), Replica.FindMayaName(99), FString());
	// Maya Y-up (10, 20, 30) is UE (10, 30, 20).
	TestTrue(TEXT("transform location"), Group->GetComponentLocation().Equals(FVector(10.0, 30.0, 20.0), 1e-4));
	TestTrue(TEXT("shape follows its transform"), Shape->GetComponentLocation().Equals(FVector(10.0, 30.0, 20.0), 1e-4));
	TestNotNull(TEXT("root actor"), Replica.GetRoot());

	// Moving the parent moves the shape.
	FLuvSceneReplica::FApplyResult Out2;
	FRequestBuilder().Xform(1, FVector(-5.0, 0.0, 100.0)).ApplyTo(Replica, Out2);
	TestTrue(TEXT("shape after move"), Shape->GetComponentLocation().Equals(FVector(-5.0, 100.0, 0.0), 1e-4));

	Replica.Clear();
	TestEqual(TEXT("cleared"), Replica.NumNodes(), 0);
	TestNull(TEXT("root removed"), Replica.GetRoot());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvReplicaHierarchyTest, "LiveUnrealViewport.Replica.Hierarchy", LUV_TEST_FLAGS)
bool FLuvReplicaHierarchyTest::RunTest(const FString& Parameters)
{
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FRequestBuilder()
		.Node(1, 0, NodeKind::Transform, "a")
		.Node(3, 0, NodeKind::Transform, "b")
		.Node(2, 1, NodeKind::Mesh, "aShape")
		.ApplyTo(Replica, Out, kRequestFullSync);

	// Reparent the shape under b.
	FRequestBuilder().Node(2, 3, NodeKind::Mesh, "aShape").ApplyTo(Replica, Out);
	TestTrue(TEXT("reparented"), Replica.FindComponent(2)->GetAttachParent() == Replica.FindComponent(3));

	// Hiding b hides its shape; showing it again shows the shape.
	FRequestBuilder().Xform(3, FVector::ZeroVector, false).ApplyTo(Replica, Out);
	TestFalse(TEXT("child hidden with its parent"), Replica.FindComponent(2)->IsVisible());
	TestTrue(TEXT("other branch visible"), Replica.FindComponent(1)->IsVisible());
	FRequestBuilder().Xform(3, FVector::ZeroVector, true).ApplyTo(Replica, Out);
	TestTrue(TEXT("child visible again"), Replica.FindComponent(2)->IsVisible());

	// A child that arrives before its parent is attached once the parent comes.
	FRequestBuilder().Node(5, 4, NodeKind::Mesh, "lateShape").Node(4, 0, NodeKind::Transform, "late").ApplyTo(Replica, Out);
	TestTrue(TEXT("late parent attached"), Replica.FindComponent(5)->GetAttachParent() == Replica.FindComponent(4));

	// Removing b removes its child too.
	FRequestBuilder().RemoveNode(3).ApplyTo(Replica, Out);
	TestNull(TEXT("b removed"), Replica.FindComponent(3));
	TestNull(TEXT("its child removed"), Replica.FindComponent(2));
	TestEqual(TEXT("remaining nodes"), Replica.NumNodes(), 3);
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvReplicaSyncTest, "LiveUnrealViewport.Replica.FullSyncAndUnknown", LUV_TEST_FLAGS)
bool FLuvReplicaSyncTest::RunTest(const FString& Parameters)
{
	UWorld* World = EditorWorld();
	if (!TestNotNull(TEXT("editor world"), World))
	{
		return false;
	}
	UPackage* LevelPackage = World->PersistentLevel->GetOutermost();
	const bool bWasDirty = LevelPackage->IsDirty();
	LevelPackage->SetDirtyFlag(false);

	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FRequestBuilder().Node(1, 0, NodeKind::Transform, "a").Node(2, 1, NodeKind::Mesh, "aShape").ApplyTo(Replica, Out, kRequestFullSync);

	FLuvSceneReplica::FApplyResult Unknown;
	FRequestBuilder().Xform(77, FVector::ZeroVector).RemoveNode(78).ApplyTo(Replica, Unknown);
	TestEqual(TEXT("unknown ids counted"), Unknown.UnknownIds, 2);
	TestEqual(TEXT("known nodes kept"), Replica.NumNodes(), 2);

	FLuvSceneReplica::FApplyResult Synced;
	FRequestBuilder().ApplyTo(Replica, Synced, kRequestFullSync);
	TestEqual(TEXT("full sync leaves no node"), Replica.NumNodes(), 0);

	Replica.Clear();
	TestFalse(TEXT("level package not dirtied"), LevelPackage->IsDirty());
	LevelPackage->SetDirtyFlag(bWasDirty);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvReplicaMeshTest, "LiveUnrealViewport.Replica.MeshTopologyRequest", LUV_TEST_FLAGS)
bool FLuvReplicaMeshTest::RunTest(const FString& Parameters)
{
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	// A frame before any topology is dropped and answered with a request.
	FRequestBuilder().Node(1, 0, NodeKind::Transform, "q").Node(2, 1, NodeKind::Mesh, "qShape").QuadFrame(2, 0xA).ApplyTo(Replica, Out, kRequestFullSync);
	TestEqual(TEXT("requested once"), Out.TopologyWanted.Num(), 1);
	TestEqual(TEXT("for the mesh"), Out.TopologyWanted.Num() ? Out.TopologyWanted[0] : 0ull, 2ull);

	ULuvMeshComponent* Mesh = Cast<ULuvMeshComponent>(Replica.FindComponent(2));
	if (!TestNotNull(TEXT("mesh component"), Mesh))
	{
		Replica.Clear();
		return false;
	}
	TestNull(TEXT("no frame kept"), Mesh->GetFrame());

	// Topology and frame together: accepted.
	FLuvSceneReplica::FApplyResult Ok;
	FRequestBuilder().QuadTopology(2, 0xA).QuadFrame(2, 0xA).ApplyTo(Replica, Ok);
	TestEqual(TEXT("nothing requested"), Ok.TopologyWanted.Num(), 0);
	TestEqual(TEXT("no bad record"), Ok.BadRecords, 0);
	TestEqual(TEXT("topology hash"), Mesh->GetTopologyHash(), 0xAull);
	TestEqual(TEXT("sections"), Mesh->GetNumSections(), 1);
	TestEqual(TEXT("section slot"), Mesh->GetSectionSlot(0), 5ull);
	TestNotNull(TEXT("frame kept"), Mesh->GetFrame());

	// A later frame for the same topology moves the vertices.
	FLuvSceneReplica::FApplyResult Moved;
	FRequestBuilder().QuadFrame(2, 0xA, 4, 3.0f).ApplyTo(Replica, Moved);
	TestTrue(TEXT("moved (Maya y is UE z)"), Mesh->GetFrame() && FMath::IsNearlyEqual(Mesh->GetFrame()->Positions[0].Z, 3.0f));

	// A stale hash, or the right hash with another vertex count, asks again.
	FLuvSceneReplica::FApplyResult Stale;
	FRequestBuilder().QuadFrame(2, 0xB).ApplyTo(Replica, Stale);
	TestEqual(TEXT("stale hash requested"), Stale.TopologyWanted.Num(), 1);
	FLuvSceneReplica::FApplyResult Count;
	FRequestBuilder().QuadFrame(2, 0xA, 5).ApplyTo(Replica, Count);
	TestEqual(TEXT("vertex count mismatch requested"), Count.TopologyWanted.Num(), 1);
	TestTrue(TEXT("old frame kept"), Mesh->GetFrame() && FMath::IsNearlyEqual(Mesh->GetFrame()->Positions[0].Z, 3.0f));

	// Two frames for one mesh in one request give one request.
	FLuvSceneReplica::FApplyResult Twice;
	FRequestBuilder().QuadFrame(2, 0xC).QuadFrame(2, 0xC).ApplyTo(Replica, Twice);
	TestEqual(TEXT("deduplicated"), Twice.TopologyWanted.Num(), 1);
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvReplicaChannelsTest, "LiveUnrealViewport.Replica.LightingChannels", LUV_TEST_FLAGS)
bool FLuvReplicaChannelsTest::RunTest(const FString& Parameters)
{
	auto Channels = [](const ULuvMeshComponent* M)
	{
		return FIntVector(M->LightingChannels.bChannel0, M->LightingChannels.bChannel1, M->LightingChannels.bChannel2);
	};
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FRequestBuilder().Node(1, 0, NodeKind::Transform, "q").Node(2, 1, NodeKind::Mesh, "qShape")
		.ApplyTo(Replica, Out, kRequestFullSync);
	ULuvMeshComponent* Mesh = Cast<ULuvMeshComponent>(Replica.FindComponent(2));
	if (!TestNotNull(TEXT("mesh component"), Mesh))
	{
		Replica.Clear();
		return false;
	}
	TestEqual(TEXT("default channel 0"), Channels(Mesh), FIntVector(1, 0, 0));

	FRequestBuilder().Node(2, 1, NodeKind::Mesh, "qShape", kNodeLightingChannels | kNodeLightingChannel1).ApplyTo(Replica, Out);
	TestEqual(TEXT("channel 1 only"), Channels(Mesh), FIntVector(0, 1, 0));
	FRequestBuilder().Node(2, 1, NodeKind::Mesh, "qShape", kNodeLightingChannels).ApplyTo(Replica, Out);
	TestEqual(TEXT("no channel"), Channels(Mesh), FIntVector(0, 0, 0));
	FRequestBuilder().Node(2, 1, NodeKind::Mesh, "qShape", kNodeCollision).ApplyTo(Replica, Out);
	TestEqual(TEXT("attribute gone: default"), Channels(Mesh), FIntVector(1, 0, 0));
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvReplicaDeformingTest, "LiveUnrealViewport.Replica.Deforming", LUV_TEST_FLAGS)
bool FLuvReplicaDeformingTest::RunTest(const FString& Parameters)
{
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FRequestBuilder().Node(1, 0, NodeKind::Transform, "q").Node(2, 1, NodeKind::Mesh, "qShape")
		.QuadTopology(2, 0xA).QuadFrame(2, 0xA).ApplyTo(Replica, Out, kRequestFullSync);
	ULuvMeshComponent* Mesh = Cast<ULuvMeshComponent>(Replica.FindComponent(2));
	if (!TestNotNull(TEXT("mesh component"), Mesh))
	{
		Replica.Clear();
		return false;
	}
	TestFalse(TEXT("first frame: rigid"), Mesh->IsDeforming());

	// The same vertices again, with only the transform moving: still rigid.
	FLuvSceneReplica::FApplyResult Same;
	FRequestBuilder().Xform(1, FVector(10, 0, 0)).QuadFrame(2, 0xA).ApplyTo(Replica, Same);
	TestFalse(TEXT("same vertices, moved transform: rigid"), Mesh->IsDeforming());

	// Vertices that move on their own make it a deforming mesh, and it stays one.
	FLuvSceneReplica::FApplyResult Moved;
	FRequestBuilder().QuadFrame(2, 0xA, 4, 3.0f).ApplyTo(Replica, Moved);
	TestTrue(TEXT("moved vertices: deforming"), Mesh->IsDeforming());
	FLuvSceneReplica::FApplyResult Still;
	FRequestBuilder().QuadFrame(2, 0xA, 4, 3.0f).ApplyTo(Replica, Still);
	TestTrue(TEXT("stops moving: still deforming"), Mesh->IsDeforming());

	// A new topology starts rigid again.
	FLuvSceneReplica::FApplyResult NewTopology;
	FRequestBuilder().QuadTopology(2, 0xB).QuadFrame(2, 0xB).ApplyTo(Replica, NewTopology);
	TestFalse(TEXT("new topology: rigid"), Mesh->IsDeforming());
	Replica.Clear();
	return true;
}

namespace
{
bool BaseColorOf(UMaterialInterface* Material, FLinearColor& Out)
{
	UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Material);
	return Mid && Mid->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("BaseColor")), Out);
}
}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvReplicaMaterialTest, "LiveUnrealViewport.Replica.Material", LUV_TEST_FLAGS)
bool FLuvReplicaMaterialTest::RunTest(const FString& Parameters)
{
	const FLinearColor Red(0.8f, 0.1f, 0.1f), Blue(0.1f, 0.2f, 0.9f), Green(0.1f, 0.7f, 0.2f);
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	// Slot 11 arrives with the mesh; slot 22 has not arrived yet.
	FRequestBuilder()
		.Node(1, 0, NodeKind::Transform, "q")
		.Node(2, 1, NodeKind::Mesh, "qShape")
		.Slot(11, Red)
		.QuadTopology(2, 0xA, 11, 22)
		.QuadFrame(2, 0xA)
		.ApplyTo(Replica, Out, kRequestFullSync);
	ULuvMeshComponent* Mesh = Cast<ULuvMeshComponent>(Replica.FindComponent(2));
	if (!TestNotNull(TEXT("mesh component"), Mesh) || !TestEqual(TEXT("two sections"), Mesh->GetNumSections(), 2))
	{
		Replica.Clear();
		return false;
	}
	FLinearColor Color;
	UMaterialInterface* First = Mesh->GetMaterial(0);
	TestTrue(TEXT("section 0 uses slot 11's base color"), BaseColorOf(First, Color) && Color.Equals(Red));
	TestTrue(TEXT("its parent is M_LuvDefault"), First && First->GetMaterial() && First->GetMaterial()->GetName() == TEXT("M_LuvDefault"));
	UMaterialInterface* Missing = Mesh->GetMaterial(1);
	TestTrue(TEXT("section 1 waits with M_LuvDefault itself"), Missing && Missing->GetName() == TEXT("M_LuvDefault"));

	// Slot 22 arrives later.
	FLuvSceneReplica::FApplyResult Later;
	FRequestBuilder().Slot(22, Blue).ApplyTo(Replica, Later);
	TestTrue(TEXT("section 1 uses slot 22's base color"), BaseColorOf(Mesh->GetMaterial(1), Color) && Color.Equals(Blue));
	TestTrue(TEXT("two different instances"), Mesh->GetMaterial(0) != Mesh->GetMaterial(1));

	// A new color for slot 11 updates the same instance.
	FLuvSceneReplica::FApplyResult Changed;
	FRequestBuilder().Slot(11, Green).ApplyTo(Replica, Changed);
	TestTrue(TEXT("same instance"), Mesh->GetMaterial(0) == First);
	TestTrue(TEXT("new color"), BaseColorOf(First, Color) && Color.Equals(Green));

	// A new topology keeps using the known slots.
	FLuvSceneReplica::FApplyResult Retopo;
	FRequestBuilder().QuadTopology(2, 0xB, 22, 11).QuadFrame(2, 0xB).ApplyTo(Replica, Retopo);
	TestTrue(TEXT("sections follow their slots"), BaseColorOf(Mesh->GetMaterial(0), Color) && Color.Equals(Blue));
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvReplicaMaterialPathTest, "LiveUnrealViewport.Replica.MaterialPath", LUV_TEST_FLAGS)
bool FLuvReplicaMaterialPathTest::RunTest(const FString& Parameters)
{
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	Param Rough;
	Rough.name = "Rough";
	Rough.kind = ParamKind::Scalar;
	Rough.value[0] = 0.25f;
	FRequestBuilder()
		.Node(1, 0, NodeKind::Transform, "q")
		.Node(2, 1, NodeKind::Mesh, "qShape")
		.SlotPath(11, "/Game/LuvTests/Materials/M_LuvTestParams.M_LuvTestParams", {Rough})
		.SlotPath(22, "/Game/LuvTests/NoSuchFolder/M_X.M_X", {})
		.BadSlot(33)
		.QuadTopology(2, 0xA, 11, 22)
		.QuadFrame(2, 0xA)
		.ApplyTo(Replica, Out, kRequestFullSync);
	ULuvMeshComponent* Mesh = Cast<ULuvMeshComponent>(Replica.FindComponent(2));
	if (!TestNotNull(TEXT("mesh component"), Mesh))
	{
		Replica.Clear();
		return false;
	}
	UMaterialInstanceDynamic* First = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(0));
	float Value = 0;
	TestTrue(TEXT("section 0: the named material with Rough set"), First && First->Parent && First->Parent->GetName() == TEXT("M_LuvTestParams") &&
		First->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Rough")), Value) && FMath::IsNearlyEqual(Value, 0.25f));
	UMaterialInterface* Second = Mesh->GetMaterial(1);
	TestTrue(TEXT("section 1: the default material for the missing one"), Second && Second->GetMaterial() &&
		Second->GetMaterial()->GetName() == TEXT("M_LuvDefault"));
	TestEqual(TEXT("two MaterialInfo (the bad record gives none)"), Out.MaterialInfos.Num(), 2);
	TestTrue(TEXT("one error, for slot 22"), Out.SlotProblems.Num() == 1 && Out.SlotProblems[0].bError && Out.SlotProblems[0].SlotId == 22);
	TestEqual(TEXT("the bad slot record is counted"), Out.BadRecords, 1);
	Replica.Clear();
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS
