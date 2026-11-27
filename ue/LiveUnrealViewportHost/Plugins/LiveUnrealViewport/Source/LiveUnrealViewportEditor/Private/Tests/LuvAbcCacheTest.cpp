// Automation tests for reading a Maya GPU cache (Alembic) as Maya values.
// The file TestData/luv_box.abc (next to the .uproject) holds a 20 x 40 x 60
// cube under a group, at x = 90..110, moving up linearly from y = -20..20 at
// frame 1 to y = 70..110 at frame 10 (24 fps), z = -30..30.
// Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.AbcCache" -testexit="Automation Test Queue Empty"
#include <vector>

#include "Editor.h"
#include "LuvAbcCache.h"
#include "LuvMeshComponent.h"
#include "LuvProtocolInclude.h"
#include "LuvSceneReplica.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace LuvAbcCacheTestHelpers
{
FString BoxFile()
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("TestData/luv_box.abc"));
}
}  // namespace LuvAbcCacheTestHelpers

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvAbcCacheFramesTest, "LiveUnrealViewport.AbcCache.Frames", LUV_TEST_FLAGS)
bool FLuvAbcCacheFramesTest::RunTest(const FString&)
{
	FLuvAbcCache Cache;
	FString Error;
	if (!TestTrue(TEXT("open: ") + Error, Cache.Open(LuvAbcCacheTestHelpers::BoxFile(), Error)))
	{
		return false;
	}
	TestEqual(TEXT("frame rate"), Cache.FramesPerSecond(), 24.0f);
	TestEqual(TEXT("first frame"), Cache.FirstFrame(), 1);
	TestEqual(TEXT("last frame"), Cache.LastFrame(), 10);
	TestEqual(TEXT("frame at 5/24 s"), Cache.FrameIndexAt(5.0 / 24.0), 5);
	TestEqual(TEXT("frame just before 5/24 s (float time)"), Cache.FrameIndexAt(5.0 / 24.0 - 1e-6), 5);
	TestEqual(TEXT("held before the first"), Cache.FrameIndexAt(-1.0), 1);
	TestEqual(TEXT("held after the last"), Cache.FrameIndexAt(100.0), 10);

	const float MinY[3] = {-20.0f, 20.0f, 70.0f};
	const int32 Frames[3] = {1, 5, 10};
	uint64 FirstHash = 0;
	for (int32 I = 0; I < 3; ++I)
	{
		FLuvAbcFrame Frame;
		if (!TestTrue(FString::Printf(TEXT("read frame %d"), Frames[I]), Cache.ReadAt(Frames[I] / 24.0, Frame)))
		{
			return false;
		}
		AddInfo(FString::Printf(TEXT("frame %d: %u vertices, %d indices, min (%.2f %.2f %.2f) max (%.2f %.2f %.2f)"),
			Frame.FrameIndex, Frame.NumVertices, Frame.Indices.Num(), Frame.BoundsMin[0], Frame.BoundsMin[1],
			Frame.BoundsMin[2], Frame.BoundsMax[0], Frame.BoundsMax[1], Frame.BoundsMax[2]));
		TestEqual(TEXT("triangles"), Frame.Indices.Num(), 36);
		TestNearlyEqual(TEXT("min x"), Frame.BoundsMin[0], 90.0f, 0.01f);
		TestNearlyEqual(TEXT("max x"), Frame.BoundsMax[0], 110.0f, 0.01f);
		TestNearlyEqual(TEXT("min y"), Frame.BoundsMin[1], MinY[I], 0.01f);
		TestNearlyEqual(TEXT("max y"), Frame.BoundsMax[1], MinY[I] + 40.0f, 0.01f);
		TestNearlyEqual(TEXT("min z"), Frame.BoundsMin[2], -30.0f, 0.01f);
		TestNearlyEqual(TEXT("max z"), Frame.BoundsMax[2], 30.0f, 0.01f);
		if (I == 0)
		{
			FirstHash = Frame.TopologyHash;
		}
		TestEqual(TEXT("topology stays"), Frame.TopologyHash, FirstHash);

		// Maya's order: counter-clockwise seen from outside (right-handed), so
		// each face normal points away from the cube's center.
		const FVector3f Center(100.0f, MinY[I] + 20.0f, 0.0f);
		int32 Outward = 0;
		for (int32 T = 0; T + 2 < Frame.Indices.Num(); T += 3)
		{
			auto P = [&](int32 K) {
				const uint32 V = Frame.Indices[T + K];
				return FVector3f(Frame.Positions[V * 3], Frame.Positions[V * 3 + 1], Frame.Positions[V * 3 + 2]);
			};
			const FVector3f Face = FVector3f::CrossProduct(P(1) - P(0), P(2) - P(0));
			const FVector3f Mid = (P(0) + P(1) + P(2)) / 3.0f;
			Outward += FVector3f::DotProduct(Face, Mid - Center) > 0.0f ? 1 : 0;
		}
		TestEqual(TEXT("triangles counter-clockwise from outside"), Outward, Frame.Indices.Num() / 3);

		// Normals point outward too.
		int32 NormalsOut = 0;
		for (uint32 V = 0; V < Frame.NumVertices; ++V)
		{
			const FVector3f N(Frame.Normals[V * 3], Frame.Normals[V * 3 + 1], Frame.Normals[V * 3 + 2]);
			const FVector3f Pos(Frame.Positions[V * 3], Frame.Positions[V * 3 + 1], Frame.Positions[V * 3 + 2]);
			NormalsOut += FVector3f::DotProduct(N, Pos - Center) > 0.0f ? 1 : 0;
		}
		TestEqual(TEXT("normals outward"), NormalsOut, int32(Frame.NumVertices));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvAbcCacheMissingTest, "LiveUnrealViewport.AbcCache.Missing", LUV_TEST_FLAGS)
bool FLuvAbcCacheMissingTest::RunTest(const FString&)
{
	FLuvAbcCache Cache;
	FString Error;
	TestFalse(TEXT("missing file"), Cache.Open(FPaths::ProjectDir() / TEXT("TestData/none.abc"), Error));
	TestTrue(TEXT("says why"), Error.Contains(TEXT("no such file")));
	FLuvAbcFrame Frame;
	TestFalse(TEXT("nothing to read"), Cache.ReadAt(0.0, Frame));
	return true;
}

namespace LuvAbcCacheTestHelpers
{
using namespace luv::protocol;

// One request: a transform with a GPU cache under it, Maya's time, and the
// cache's file when given.
void Apply(FLuvSceneReplica& Replica, FLuvSceneReplica::FApplyResult& Out, double Seconds, const FString& File,
	const char* GeometryPath = "|", uint32 Flags = 0)
{
	std::vector<std::byte> Block(1 << 16);
	RecordWriter W = beginRequest(Block.data(), uint32(Block.size()));
	if (TimeRecord* T = W.begin<TimeRecord>())
	{
		T->seconds = Seconds;
		T->fps = 24.0;
		T->frame = Seconds * 24.0;
		W.end(T);
	}
	if (Flags & kRequestFullSync)
	{
		for (const auto& [Id, Parent, Kind, Name] : {std::tuple<uint64, uint64, NodeKind, const char*>{1, 0, NodeKind::Transform, "set"},
				 {2, 1, NodeKind::GpuCache, "setShape"}})
		{
			NodeUpsertRecord* U = W.begin<NodeUpsertRecord>();
			U->id = Id;
			U->parentId = Parent;
			U->kind = uint32(Kind);
			U->name = W.appendString(Name);
			W.end(U);
		}
	}
	if (!File.IsEmpty())
	{
		GpuCacheRecord* G = W.begin<GpuCacheRecord>();
		G->id = 2;
		G->filePath = W.appendString(TCHAR_TO_UTF8(*File));
		G->geometryPath = W.appendString(GeometryPath);
		W.end(G);
	}
	check(finishRequest(W, 1, Flags));
	Replica.Apply(GEditor->GetEditorWorldContext().World(), Block.data(), W.used(), LuvCoords::EMayaUp::Y, Out);
}
}  // namespace LuvAbcCacheTestHelpers

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvAbcCacheReplicaTest, "LiveUnrealViewport.AbcCache.Replica", LUV_TEST_FLAGS)
bool FLuvAbcCacheReplicaTest::RunTest(const FString&)
{
	using namespace LuvAbcCacheTestHelpers;
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	Apply(Replica, Out, 5.0 / 24.0, BoxFile(), "|", luv::protocol::kRequestFullSync);
	TestEqual(TEXT("no error"), Out.NodeErrors.Num(), 0);
	TestEqual(TEXT("no bad record"), Out.BadRecords, 0);
	ULuvMeshComponent* Mesh = Cast<ULuvMeshComponent>(Replica.FindComponent(2));
	if (!TestNotNull(TEXT("a streamed mesh for the cache"), Mesh) || !TestNotNull(TEXT("with a frame"), Mesh->GetFrame()))
	{
		Replica.Clear();
		return false;
	}
	// Maya (x, y, z) is UE (x, z, y): frame 5 has Maya y 20..60, z -30..30.
	auto Bounds = [&]() { return FBox3f(Mesh->GetFrame()->Positions); };
	FBox3f Box = Bounds();
	AddInfo(FString::Printf(TEXT("frame 5 UE bounds %s"), *Box.ToString()));
	TestNearlyEqual(TEXT("x"), Box.Min.X, 90.0f, 0.01f);
	TestNearlyEqual(TEXT("UE y = Maya z"), Box.Min.Y, -30.0f, 0.01f);
	TestNearlyEqual(TEXT("UE z = Maya y"), Box.Min.Z, 20.0f, 0.01f);
	TestEqual(TEXT("one section"), Mesh->GetNumSections(), 1);
	const uint64 Hash = Mesh->GetTopologyHash();

	// Maya's time moves on: the next request (no cache record) shows frame 10.
	FLuvSceneReplica::FApplyResult Later;
	Apply(Replica, Later, 10.0 / 24.0, FString());
	Box = Bounds();
	TestNearlyEqual(TEXT("frame 10 UE z = Maya y"), Box.Min.Z, 70.0f, 0.01f);
	TestEqual(TEXT("same topology"), Mesh->GetTopologyHash(), Hash);

	// A sub-path: shown whole, with a note.
	FLuvSceneReplica::FApplyResult Sub;
	Apply(Replica, Sub, 10.0 / 24.0, BoxFile(), "|rig|box");
	TestEqual(TEXT("note on the geometry path"), Sub.NodeErrors.Num(), 1);

	// A missing file: a node error naming it.
	FLuvSceneReplica::FApplyResult Missing;
	Apply(Replica, Missing, 10.0 / 24.0, FPaths::ProjectDir() / TEXT("TestData/none.abc"));
	TestEqual(TEXT("error for the missing file"), Missing.NodeErrors.Num(), 1);
	TestTrue(TEXT("says why"), Missing.NodeErrors.Num() == 1 && Missing.NodeErrors[0].Message.Contains(TEXT("no such file")));
	Replica.Clear();
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS
