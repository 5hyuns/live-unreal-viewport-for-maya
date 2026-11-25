// Automation tests for collision on streamed meshes (NodeUpsert collision
// flag). Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.Collision" -testexit="Automation Test Queue Empty"
#include <limits>
#include <vector>

#include "Editor.h"
#include "Engine/World.h"
#include "Async/TaskGraphInterfaces.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "LuvMeshData.h"
#include "LuvMeshComponent.h"
#include "LuvProtocolInclude.h"
#include "LuvSceneReplica.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

using namespace luv::protocol;

namespace LuvCollisionTestHelpers
{
constexpr double kHalf = 100.0;  // the plane is 200 x 200 cm

UWorld* World()
{
	return GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
}

struct FBuilder
{
	std::vector<std::byte> Block = std::vector<std::byte>(1 << 16);
	RecordWriter Writer = beginRequest(Block.data(), uint32(Block.size()));

	// A transform at a Maya translation (id Id) with a mesh shape under it (Id + 1).
	FBuilder& MeshNode(uint64 Id, const FVector& MayaTranslation, bool bCollision)
	{
		Upsert(Id, 0, NodeKind::Transform, "plane", 0);
		Upsert(Id + 1, Id, NodeKind::Mesh, "planeShape", bCollision ? uint32(kNodeCollision) : 0u);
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
			T->visible = 1;
		}
		Writer.end(T);
		return *this;
	}

	FBuilder& Upsert(uint64 Id, uint64 Parent, NodeKind Kind, const char* Name, uint32 Flags)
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

	// A horizontal plane in Maya (Y up), 2 triangles facing up.
	FBuilder& PlaneTopology(uint64 Id)
	{
		MeshTopologyRecord* R = Writer.begin<MeshTopologyRecord>();
		if (R)
		{
			R->id = Id;
			R->topologyHash = 77;
			R->vertexCount = 4;
			R->indexCount = 6;
			const MeshSection Section{5, 0, 6};
			R->sections = Writer.appendArray(&Section, 1);
			const uint32 Indices[6] = {0, 2, 1, 1, 2, 3};
			R->indices = Writer.appendArray(Indices, 6);
			const float UV[8] = {0, 0, 1, 0, 0, 1, 1, 1};
			R->uv0 = Writer.appendArray(UV, 8);
			R->bboxMin[0] = R->bboxMin[2] = -float(kHalf);
			R->bboxMax[0] = R->bboxMax[2] = float(kHalf);
		}
		Writer.end(R);
		return *this;
	}

	// The plane's vertices at Maya height Lift.
	FBuilder& PlaneFrame(uint64 Id, float Lift)
	{
		MeshFrameRecord* R = Writer.begin<MeshFrameRecord>();
		if (R)
		{
			R->id = Id;
			R->topologyHash = 77;
			R->vertexCount = 4;
			std::vector<float> P(12, 0.0f), N(12, 0.0f);
			for (uint32 V = 0; V < 4; ++V)
			{
				P[V * 3] = (V & 1) ? float(kHalf) : -float(kHalf);
				P[V * 3 + 1] = Lift;
				P[V * 3 + 2] = (V >> 1) ? float(kHalf) : -float(kHalf);
				N[V * 3 + 1] = 1.0f;
			}
			R->positions = Writer.appendArray(P.data(), 12);
			R->normals = Writer.appendArray(N.data(), 12);
		}
		Writer.end(R);
		return *this;
	}

	void ApplyTo(FLuvSceneReplica& Replica, FLuvSceneReplica::FApplyResult& Out)
	{
		check(finishRequest(Writer, 1, 0));
		Replica.Apply(World(), Block.data(), Writer.used(), LuvCoords::EMayaUp::Y, Out);
	}
};

// The height (UE Z) where a vertical line through the mesh's origin hits it,
// or NaN when it does not.
double HitHeight(ULuvMeshComponent* Mesh)
{
	const FVector Origin = Mesh->GetComponentLocation();
	FHitResult Hit;
	FCollisionQueryParams Params(TEXT("LuvCollisionTest"), true);
	const bool bHit = Mesh->LineTraceComponent(Hit, Origin + FVector(10.0, 10.0, 1000.0), Origin + FVector(10.0, 10.0, -1000.0), Params);
	return bHit ? Hit.Location.Z - Origin.Z : std::numeric_limits<double>::quiet_NaN();
}
// Runs the game thread's queued work until the mesh's collision cook is done
// (it finishes on the game thread); false after 10 s. GameThreadMs, when
// given, gets the time that queued work took (the swap to the new body).
bool WaitForCook(ULuvMeshComponent* Mesh, double* GameThreadMs = nullptr)
{
	const double Deadline = FPlatformTime::Seconds() + 10.0;
	while (Mesh->IsCollisionCooking())
	{
		if (FPlatformTime::Seconds() > Deadline)
		{
			return false;
		}
		const double T0 = FPlatformTime::Seconds();
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		if (GameThreadMs)
		{
			*GameThreadMs += (FPlatformTime::Seconds() - T0) * 1000.0;
		}
		FPlatformProcess::Sleep(0.001f);
	}
	return true;
}
}  // namespace LuvCollisionTestHelpers

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCollisionFlagTest, "LiveUnrealViewport.Collision.Flag", LUV_TEST_FLAGS)
bool FLuvCollisionFlagTest::RunTest(const FString& Parameters)
{
	using namespace LuvCollisionTestHelpers;
	if (!TestNotNull(TEXT("editor world"), World()))
	{
		return false;
	}
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FBuilder()
		.MeshNode(2, FVector(50000.0, 0.0, 0.0), true).PlaneTopology(3).PlaneFrame(3, 20.0f)
		.MeshNode(12, FVector(-50000.0, 0.0, 0.0), false).PlaneTopology(13).PlaneFrame(13, 20.0f)
		.ApplyTo(Replica, Out);
	ULuvMeshComponent* With = Cast<ULuvMeshComponent>(Replica.FindComponent(3));
	ULuvMeshComponent* Without = Cast<ULuvMeshComponent>(Replica.FindComponent(13));
	if (!TestTrue(TEXT("meshes"), With && Without))
	{
		return false;
	}
	TestTrue(TEXT("cook done"), WaitForCook(With));
	TestTrue(TEXT("flagged mesh collides"), With->IsCollisionEnabled());
	TestEqual(TEXT("trace hits the plane"), HitHeight(With), 20.0, 0.1);
	TestFalse(TEXT("other mesh does not collide"), Without->IsCollisionEnabled());
	TestTrue(TEXT("trace misses it"), FMath::IsNaN(HitHeight(Without)));

	// The flag goes off with the next NodeUpsert.
	FBuilder().Upsert(3, 2, NodeKind::Mesh, "planeShape", 0).ApplyTo(Replica, Out);
	TestFalse(TEXT("flag off: no collision"), With->IsCollisionEnabled());
	TestTrue(TEXT("flag off: trace misses"), FMath::IsNaN(HitHeight(With)));
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCollisionMoveTest, "LiveUnrealViewport.Collision.FollowsFrames", LUV_TEST_FLAGS)
bool FLuvCollisionMoveTest::RunTest(const FString& Parameters)
{
	using namespace LuvCollisionTestHelpers;
	if (!TestNotNull(TEXT("editor world"), World()))
	{
		return false;
	}
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FBuilder().MeshNode(2, FVector(50000.0, 0.0, 50000.0), true).PlaneTopology(3).PlaneFrame(3, 0.0f).ApplyTo(Replica, Out);
	ULuvMeshComponent* Mesh = Cast<ULuvMeshComponent>(Replica.FindComponent(3));
	if (!TestNotNull(TEXT("mesh"), Mesh))
	{
		return false;
	}
	TestTrue(TEXT("first frame starts a cook"), Mesh->IsCollisionCooking());
	TestTrue(TEXT("first cook done"), WaitForCook(Mesh));
	TestEqual(TEXT("first frame's place"), HitHeight(Mesh), 0.0, 0.1);

	// Position-only frames rebuild the collision at most once per second.
	FBuilder().PlaneFrame(3, 50.0f).ApplyTo(Replica, Out);
	TestEqual(TEXT("within the second: still the old place"), HitHeight(Mesh), 0.0, 0.1);
	FPlatformProcess::Sleep(1.1f);
	Mesh->TickComponent(0.0f, LEVELTICK_All, nullptr);
	TestTrue(TEXT("after a second: a new cook"), Mesh->IsCollisionCooking());
	TestEqual(TEXT("while it cooks: the old body answers"), HitHeight(Mesh), 0.0, 0.1);
	TestTrue(TEXT("second cook done"), WaitForCook(Mesh));
	TestEqual(TEXT("after a second: the new place"), HitHeight(Mesh), 50.0, 0.1);
	TestEqual(TEXT("two cooks"), Mesh->GetCollisionCookCount(), 2);
	Replica.Clear();
	return true;
}

// How long the collision cook takes for a grid of 5k, 50k and 500k
// triangles: on the game thread (luv.CollisionCookAsync 0), and with the
// worker-thread cook the game thread's share and the time until the new body
// is in use. Reported, not judged.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCollisionCookCostTest, "LiveUnrealViewport.Collision.CookCost", LUV_TEST_FLAGS)
bool FLuvCollisionCookCostTest::RunTest(const FString& Parameters)
{
	using namespace LuvCollisionTestHelpers;
	UWorld* InWorld = World();
	if (!TestNotNull(TEXT("editor world"), InWorld))
	{
		return false;
	}
	for (const int32 Side : {50, 158, 500})  // 2 * Side^2 triangles
	{
		FActorSpawnParameters Params;
		Params.ObjectFlags = RF_Transient;
		AActor* Owner = InWorld->SpawnActor<AActor>(AActor::StaticClass(), FTransform(FVector(0.0, 0.0, -20000.0)), Params);
		ULuvMeshComponent* Mesh = NewObject<ULuvMeshComponent>(Owner, TEXT("gridShape"), RF_Transient);
		Owner->SetRootComponent(Mesh);
		Mesh->RegisterComponent();

		const int32 N = Side + 1;
		FLuvMeshTopologyData Topology;
		Topology.Hash = 1000 + Side;
		Topology.NumVertices = uint32(N * N);
		for (int32 Y = 0; Y < Side; ++Y)
		{
			for (int32 X = 0; X < Side; ++X)
			{
				const uint32 A = uint32(Y * N + X), B = A + 1, C = A + uint32(N), D = C + 1;
				Topology.Indices.Append({A, C, B, B, C, D});
			}
		}
		Topology.Sections = {{1, 0, uint32(Topology.Indices.Num())}};
		Topology.LocalBounds = FBox3f(FVector3f(0, 0, 0), FVector3f(1000, 1000, 10));
		auto MakeFrame = [&](float Z) {
			FLuvMeshFrameData Frame;
			Frame.Hash = Topology.Hash;
			Frame.Positions.Reserve(N * N);
			for (int32 Y = 0; Y < N; ++Y)
			{
				for (int32 X = 0; X < N; ++X)
				{
					Frame.Positions.Add(FVector3f(1000.0f * X / Side, 1000.0f * Y / Side, Z + 5.0f * FMath::Sin(0.3f * X)));
				}
			}
			Frame.TangentZ.Init(FVector3f(0, 0, 1), N * N);
			Frame.LocalBounds = FBox3f(FVector3f(0, 0, Z - 5), FVector3f(1000, 1000, Z + 5));
			return Frame;
		};
		const int32 Triangles = Topology.Indices.Num() / 3;
		Mesh->SetTopology(MoveTemp(Topology));
		Mesh->ApplyFrame(MakeFrame(0.0f));

		IConsoleVariable* Async = IConsoleManager::Get().FindConsoleVariable(TEXT("luv.CollisionCookAsync"));
		const int32 AsyncBefore = Async->GetInt();
		Async->Set(0, ECVF_SetByCode);
		double T0 = FPlatformTime::Seconds();
		Mesh->SetMayaCollision(true);  // cooks right away
		const double FirstMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		FPlatformProcess::Sleep(1.05f);
		T0 = FPlatformTime::Seconds();
		Mesh->ApplyFrame(MakeFrame(20.0f));  // a second later: cooks again
		const double MovedMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		TestEqual(FString::Printf(TEXT("%d triangles: two cooks"), Triangles), Mesh->GetCollisionCookCount(), 2);

		Async->Set(1, ECVF_SetByCode);
		FPlatformProcess::Sleep(1.05f);
		T0 = FPlatformTime::Seconds();
		Mesh->ApplyFrame(MakeFrame(40.0f));  // starts a cook on a worker thread
		const double StartMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		double SwapMs = 0.0;
		TestTrue(FString::Printf(TEXT("%d triangles: worker cook done"), Triangles), WaitForCook(Mesh, &SwapMs));
		const double DoneMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		TestEqual(FString::Printf(TEXT("%d triangles: three cooks"), Triangles), Mesh->GetCollisionCookCount(), 3);
		Async->Set(AsyncBefore, ECVF_SetByCode);

		AddInfo(FString::Printf(TEXT("collision cook, %d triangles: game thread first %.1f ms, moved %.1f ms; worker: game thread %.1f ms to start, %.1f ms to swap, in use after %.1f ms"),
			Triangles, FirstMs, MovedMs, StartMs, SwapMs, DoneMs));
		UE_LOG(LogTemp, Display, TEXT("LUVCOOK %d triangles: game thread first %.1f ms, moved %.1f ms; worker: game thread %.1f ms to start, %.1f ms to swap, in use after %.1f ms"),
			Triangles, FirstMs, MovedMs, StartMs, SwapMs, DoneMs);
		InWorld->DestroyActor(Owner);
	}
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS
