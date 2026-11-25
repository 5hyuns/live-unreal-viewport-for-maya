// Automation tests for Maya engine actor nodes in FLuvSceneReplica (records
// built here, applied directly). Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.EngineActor" -testexit="Automation Test Queue Empty"
#include <string>
#include <vector>

#include "Animation/SkeletalMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "LuvProtocolInclude.h"
#include "LuvSceneReplica.h"
#include "Misc/AutomationTest.h"
#include "NiagaraActor.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

using namespace luv::protocol;

namespace LuvEngineActorTestHelpers
{
const char* kCube = "/Engine/BasicShapes/Cube.Cube";
const char* kBlueprint = "/Engine/EngineSky/BP_Sky_Sphere.BP_Sky_Sphere";
const char* kNiagara = "/Niagara/DefaultAssets/Templates/Systems/RadialBurst.RadialBurst";
const char* kSkeletal = "/Engine/EngineMeshes/SkeletalCube.SkeletalCube";
const char* kMaterial = "/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial";

UWorld* World()
{
	return GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
}

struct FBuilder
{
	std::vector<std::byte> Block = std::vector<std::byte>(1 << 16);
	RecordWriter Writer = beginRequest(Block.data(), uint32(Block.size()));

	// A transform at a Maya translation with an engine actor shape under it (ids Id, Id + 1).
	FBuilder& ActorNode(uint64 Id, const char* Name, const FVector& MayaTranslation)
	{
		for (int32 K = 0; K < 2; ++K)
		{
			NodeUpsertRecord* R = Writer.begin<NodeUpsertRecord>();
			if (R)
			{
				R->id = Id + K;
				R->parentId = K ? Id : 0;
				R->kind = uint32(K ? NodeKind::EngineActor : NodeKind::Transform);
				R->name = Writer.appendString(K ? std::string(Name) + "Shape" : std::string(Name));
			}
			Writer.end(R);
		}
		return Transform(Id, MayaTranslation, true);
	}

	FBuilder& Transform(uint64 Id, const FVector& MayaTranslation, bool bVisible)
	{
		TransformRecord* T = Writer.begin<TransformRecord>();
		if (T)
		{
			T->id = Id;
			for (int32 I = 0; I < 4; ++I)
			{
				T->world.m[I][I] = 1.0;
			}
			T->world.m[3][0] = MayaTranslation.X;
			T->world.m[3][1] = MayaTranslation.Y;
			T->world.m[3][2] = MayaTranslation.Z;
			T->visible = bVisible ? 1 : 0;
		}
		Writer.end(T);
		return *this;
	}

	FBuilder& Actor(uint64 Id, const char* Path, const std::vector<Param>& Props = {})
	{
		EngineActorRecord* R = Writer.begin<EngineActorRecord>();
		const StringRef PathRef = Writer.appendString(Path);
		const ArrayRef PropsRef = appendParams(Writer, Props);
		if (R)
		{
			R->id = Id;
			R->assetPath = PathRef;
			R->props = PropsRef;
		}
		Writer.end(R);
		return *this;
	}

	FBuilder& Remove(uint64 Id)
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
		Replica.Apply(World(), Block.data(), Writer.used(), LuvCoords::EMayaUp::Y, Out);
	}
};

Param Scalar(const char* Name, float Value)
{
	Param P;
	P.name = Name;
	P.kind = ParamKind::Scalar;
	P.value[0] = Value;
	return P;
}

Param Switch(const char* Name, bool bValue)
{
	Param P;
	P.name = Name;
	P.kind = ParamKind::Switch;
	P.value[0] = bValue ? 1.0f : 0.0f;
	return P;
}
}  // namespace LuvEngineActorTestHelpers

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvEngineActorTypesTest, "LiveUnrealViewport.EngineActor.Types", LUV_TEST_FLAGS)
bool FLuvEngineActorTypesTest::RunTest(const FString& Parameters)
{
	using namespace LuvEngineActorTestHelpers;
	if (!TestNotNull(TEXT("editor world"), World()))
	{
		return false;
	}
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FBuilder()
		.ActorNode(2, "chair", FVector(100.0, 0.0, 0.0)).Actor(3, kCube)
		.ActorNode(12, "sky", FVector(0.0, 0.0, 0.0)).Actor(13, kBlueprint)
		.ActorNode(22, "burst", FVector(0.0, 50.0, 0.0)).Actor(23, kNiagara)
		.ActorNode(32, "rig", FVector(0.0, 0.0, -30.0)).Actor(33, kSkeletal)
		.ApplyTo(Replica, Out);
	TestEqual(TEXT("no node errors"), Out.NodeErrors.Num(), 0);

	AStaticMeshActor* Chair = Cast<AStaticMeshActor>(Replica.FindActor(3));
	if (TestNotNull(TEXT("static mesh actor"), Chair))
	{
		TestEqual(TEXT("mesh"), Chair->GetStaticMeshComponent()->GetStaticMesh()->GetPathName(), FString(kCube));
		TestTrue(TEXT("transient"), Chair->HasAnyFlags(RF_Transient));
		TestTrue(TEXT("at the node"), Chair->GetActorLocation().Equals(Replica.FindComponent(3)->GetComponentLocation(), 0.01));
		TestTrue(TEXT("moved by Maya"), !Chair->GetActorLocation().IsNearlyZero());
	}
	UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, UTF8_TO_TCHAR(kBlueprint));
	AActor* Sky = Replica.FindActor(13);
	if (TestNotNull(TEXT("blueprint actor"), Sky) && TestNotNull(TEXT("blueprint asset"), Blueprint))
	{
		TestTrue(TEXT("blueprint class"), Sky->GetClass() == Blueprint->GeneratedClass);
	}
	ANiagaraActor* Burst = Cast<ANiagaraActor>(Replica.FindActor(23));
	if (TestNotNull(TEXT("niagara actor"), Burst))
	{
		const UNiagaraSystem* System = Burst->GetNiagaraComponent()->GetAsset();
		TestTrue(TEXT("niagara system"), System && System->GetPathName() == FString(kNiagara));
	}
	TestNotNull(TEXT("skeletal mesh actor"), Cast<ASkeletalMeshActor>(Replica.FindActor(33)));
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvEngineActorRespawnTest, "LiveUnrealViewport.EngineActor.PathChangeRespawns", LUV_TEST_FLAGS)
bool FLuvEngineActorRespawnTest::RunTest(const FString& Parameters)
{
	using namespace LuvEngineActorTestHelpers;
	if (!TestNotNull(TEXT("editor world"), World()))
	{
		return false;
	}
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FBuilder().ActorNode(2, "thing", FVector::ZeroVector).Actor(3, kCube).ApplyTo(Replica, Out);
	TWeakObjectPtr<AActor> First = Replica.FindActor(3);
	TestTrue(TEXT("spawned"), First.IsValid());

	FBuilder().Actor(3, kCube).ApplyTo(Replica, Out);
	TestTrue(TEXT("same path keeps the actor"), Replica.FindActor(3) == First.Get());

	FBuilder().Actor(3, kSkeletal).ApplyTo(Replica, Out);
	AActor* Second = Replica.FindActor(3);
	TestTrue(TEXT("respawned as the new type"), Cast<ASkeletalMeshActor>(Second) != nullptr);
	TestTrue(TEXT("old actor gone"), !First.IsValid() || First->IsActorBeingDestroyed());
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvEngineActorPropsTest, "LiveUnrealViewport.EngineActor.Props", LUV_TEST_FLAGS)
bool FLuvEngineActorPropsTest::RunTest(const FString& Parameters)
{
	using namespace LuvEngineActorTestHelpers;
	if (!TestNotNull(TEXT("editor world"), World()))
	{
		return false;
	}
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	// InitialLifeSpan is an actor property, CastShadow one of the root
	// (static mesh) component; Bogus names nothing.
	FBuilder()
		.ActorNode(2, "thing", FVector::ZeroVector)
		.Actor(3, kCube, {Scalar("InitialLifeSpan", 0.0f), Switch("CastShadow", false), Scalar("Bogus", 1.0f)})
		.ApplyTo(Replica, Out);
	AStaticMeshActor* Actor = Cast<AStaticMeshActor>(Replica.FindActor(3));
	if (!TestNotNull(TEXT("actor"), Actor))
	{
		return false;
	}
	TestFalse(TEXT("root component property set"), Actor->GetStaticMeshComponent()->CastShadow != 0);
	TestEqual(TEXT("one warning"), Out.Warnings.Num(), 1);
	TestTrue(TEXT("warning names the prop"), Out.Warnings.Num() == 1 && Out.Warnings[0].Contains(TEXT("Bogus")));

	FLuvSceneReplica::FApplyResult Again;
	FBuilder().Actor(3, kCube, {Switch("CastShadow", true), Scalar("Bogus", 2.0f)}).ApplyTo(Replica, Again);
	TestTrue(TEXT("changed prop applied"), Actor->GetStaticMeshComponent()->CastShadow != 0);
	TestEqual(TEXT("unknown prop warned once"), Again.Warnings.Num(), 0);
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvEngineActorErrorTest, "LiveUnrealViewport.EngineActor.Errors", LUV_TEST_FLAGS)
bool FLuvEngineActorErrorTest::RunTest(const FString& Parameters)
{
	using namespace LuvEngineActorTestHelpers;
	if (!TestNotNull(TEXT("editor world"), World()))
	{
		return false;
	}
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FBuilder()
		.ActorNode(2, "mat", FVector::ZeroVector).Actor(3, kMaterial)
		.ActorNode(12, "gone", FVector::ZeroVector).Actor(13, "/Game/Missing/SM_Nothing.SM_Nothing")
		.ApplyTo(Replica, Out);
	TestNull(TEXT("no actor for a material"), Replica.FindActor(3));
	TestNull(TEXT("no actor for a missing asset"), Replica.FindActor(13));
	TestEqual(TEXT("two node errors"), Out.NodeErrors.Num(), 2);
	for (const FLuvNodeError& E : Out.NodeErrors)
	{
		TestEqual(TEXT("error code"), E.Code, E.Id == 3 ? uint32(3) : uint32(1));
		TestFalse(TEXT("message"), E.Message.IsEmpty());
	}

	// A good path afterwards spawns; repeating the bad one does not repeat the error.
	FLuvSceneReplica::FApplyResult Again;
	FBuilder().Actor(3, kCube).Actor(13, "/Game/Missing/SM_Nothing.SM_Nothing").ApplyTo(Replica, Again);
	TestNotNull(TEXT("spawned after the fix"), Replica.FindActor(3));
	TestEqual(TEXT("same bad path reported once"), Again.NodeErrors.Num(), 0);
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvEngineActorRemoveTest, "LiveUnrealViewport.EngineActor.RemoveAndHide", LUV_TEST_FLAGS)
bool FLuvEngineActorRemoveTest::RunTest(const FString& Parameters)
{
	using namespace LuvEngineActorTestHelpers;
	if (!TestNotNull(TEXT("editor world"), World()))
	{
		return false;
	}
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FBuilder()
		.ActorNode(2, "a", FVector::ZeroVector).Actor(3, kCube)
		.ActorNode(12, "b", FVector::ZeroVector).Actor(13, kCube)
		.ApplyTo(Replica, Out);
	TWeakObjectPtr<AActor> A = Replica.FindActor(3);
	AActor* B = Replica.FindActor(13);
	if (!TestTrue(TEXT("spawned"), A.IsValid() && B))
	{
		return false;
	}

	FBuilder().Transform(12, FVector::ZeroVector, false).ApplyTo(Replica, Out);
	TestTrue(TEXT("hidden with its transform"), B->IsHidden());
	FBuilder().Transform(12, FVector::ZeroVector, true).ApplyTo(Replica, Out);
	TestFalse(TEXT("shown again"), B->IsHidden());

	FBuilder().Remove(3).Remove(2).ApplyTo(Replica, Out);
	TestTrue(TEXT("NodeRemove destroys the actor"), !A.IsValid() || A->IsActorBeingDestroyed());
	TestNull(TEXT("no actor for the removed node"), Replica.FindActor(3));

	TWeakObjectPtr<AActor> WeakB = B;
	FBuilder().ApplyTo(Replica, Out, kRequestFullSync);
	TestTrue(TEXT("full sync destroys it"), !WeakB.IsValid() || WeakB->IsActorBeingDestroyed());
	Replica.Clear();
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS
