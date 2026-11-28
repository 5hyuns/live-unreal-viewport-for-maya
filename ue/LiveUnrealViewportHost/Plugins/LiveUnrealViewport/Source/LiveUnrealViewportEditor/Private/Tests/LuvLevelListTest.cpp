// Automation tests for the level list Maya's |UE_Level group shows
// (FLuvLevelList) and for picking level actors in Maya's view (LuvLevelPick).
// The pick test draws, so it needs a renderer (-RenderOffscreen, not -nullrhi):
//   UnrealEditor-Cmd <uproject> -RenderOffscreen -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.LevelPick" -testexit="Automation Test Queue Empty"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "LuvLevelList.h"
#include "LuvLevelPick.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "RenderingThread.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace LuvLevelListTestHelpers
{
const FLuvLevelActorInfo* Find(const TArray<FLuvLevelActorInfo>& Infos, const FString& Guid)
{
	return Infos.FindByPredicate([&Guid](const FLuvLevelActorInfo& I) { return I.Guid == Guid; });
}

AStaticMeshActor* SpawnCube(UWorld* World, const FVector& Location, double Scale)
{
	AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(Location, FRotator::ZeroRotator);
	if (Actor)
	{
		Actor->GetStaticMeshComponent()->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
		Actor->SetActorScale3D(FVector(Scale));
	}
	return Actor;
}
}  // namespace LuvLevelListTestHelpers

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLevelListTest, "LiveUnrealViewport.LevelList.AddRenameRemove", LUV_TEST_FLAGS)
bool FLuvLevelListTest::RunTest(const FString&)
{
	using namespace LuvLevelListTestHelpers;
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!TestNotNull(TEXT("editor world"), World))
	{
		return false;
	}
	AStaticMeshActor* Actor = SpawnCube(World, FVector(10, 20, 30), 1.0);
	if (!TestNotNull(TEXT("actor"), Actor))
	{
		return false;
	}
	Actor->SetActorLabel(TEXT("LuvListChair"));
	Actor->SetFolderPath(TEXT("Props/Chairs"));
	const FString Guid = Actor->GetActorGuid().ToString(EGuidFormats::Digits);

	FLuvLevelList List;
	FLuvLevelList::FOut Out;
	List.Tick(World, nullptr, 0.0, Out);
	TestTrue(TEXT("nothing before Maya asks"), Out.IsEmpty());

	List.Start();
	List.Tick(World, nullptr, 0.0, Out);
	const FLuvLevelActorInfo* Info = Find(Out.Upserts, Guid);
	TestNotNull(TEXT("listed"), Info);
	TestTrue(TEXT("list done"), Out.ListDone >= 1);
	TestEqual(TEXT("list done counts the upserts"), Out.ListDone, Out.Upserts.Num());
	if (Info)
	{
		TestEqual(TEXT("label"), Info->Label, FString(TEXT("LuvListChair")));
		TestEqual(TEXT("folder"), Info->Folder, FString(TEXT("Props/Chairs")));
		TestTrue(TEXT("place"), Info->World.GetLocation().Equals(FVector(10, 20, 30), 1e-6));
		TestTrue(TEXT("bounds"), Info->LocalBounds.IsValid != 0);
	}

	FLuvLevelList::FOut Quiet;
	List.Tick(World, nullptr, 0.1, Quiet);
	TestTrue(TEXT("no scan before the period"), Quiet.IsEmpty());
	List.Tick(World, nullptr, 1.0, Quiet);
	TestTrue(TEXT("nothing changed: nothing told"), Quiet.IsEmpty());

	Actor->SetActorLabel(TEXT("LuvListStool"));
	FLuvLevelList::FOut Renamed;
	List.Tick(World, nullptr, 2.0, Renamed);
	TestEqual(TEXT("rename: one upsert"), Renamed.Upserts.Num(), 1);
	TestTrue(TEXT("rename: the new label"), Renamed.Upserts.Num() == 1 && Renamed.Upserts[0].Label == TEXT("LuvListStool"));
	TestEqual(TEXT("rename: no list done"), Renamed.ListDone, -1);

	Actor->SetFolderPath(TEXT("Props"));
	FLuvLevelList::FOut Moved;
	List.Tick(World, nullptr, 3.0, Moved);
	TestTrue(TEXT("folder change told"), Moved.Upserts.Num() == 1 && Moved.Upserts[0].Folder == TEXT("Props"));

	World->DestroyActor(Actor);
	FLuvLevelList::FOut Gone;
	List.Tick(World, nullptr, 4.0, Gone);
	TestTrue(TEXT("deleted: removed"), Gone.Removed.Contains(Guid));

	// An actor under Maya's root is not listed.
	AStaticMeshActor* Root = SpawnCube(World, FVector::ZeroVector, 1.0);
	AStaticMeshActor* Child = SpawnCube(World, FVector::ZeroVector, 1.0);
	Child->AttachToActor(Root, FAttachmentTransformRules::KeepWorldTransform);
	TestFalse(TEXT("root not listed"), FLuvLevelList::IsListed(Root, Root));
	TestFalse(TEXT("child of root not listed"), FLuvLevelList::IsListed(Child, Root));
	TestTrue(TEXT("child listed without that root"), FLuvLevelList::IsListed(Child, nullptr));
	World->DestroyActor(Child);
	World->DestroyActor(Root);
	List.Stop();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLevelPickRectTest, "LiveUnrealViewport.LevelPick.Rect", LUV_TEST_FLAGS)
bool FLuvLevelPickRectTest::RunTest(const FString&)
{
	FIntRect Rect;
	bool bSingle = false;
	TestTrue(TEXT("parsed"), LuvLevelPick::ParseRect(TEXT("0.25 0.5 0.75 1 1"), 200, 100, Rect, bSingle));
	TestEqual(TEXT("rect"), Rect, FIntRect(50, 50, 150, 100));
	TestTrue(TEXT("single"), bSingle);
	TestTrue(TEXT("a point is one pixel"), LuvLevelPick::ParseRect(TEXT("0.5 0.5 0.5 0.5 0"), 200, 100, Rect, bSingle));
	TestEqual(TEXT("one pixel"), Rect.Area(), 1);
	TestFalse(TEXT("marquee"), bSingle);
	TestTrue(TEXT("swapped corners"), LuvLevelPick::ParseRect(TEXT("1 1 0 0 0"), 10, 10, Rect, bSingle));
	TestEqual(TEXT("whole image"), Rect, FIntRect(0, 0, 10, 10));
	TestFalse(TEXT("four numbers"), LuvLevelPick::ParseRect(TEXT("0 0 1 1"), 10, 10, Rect, bSingle));
	TestFalse(TEXT("no image"), LuvLevelPick::ParseRect(TEXT("0 0 1 1 0"), 0, 10, Rect, bSingle));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLevelPickTest, "LiveUnrealViewport.LevelPick.Pick", LUV_TEST_FLAGS)
bool FLuvLevelPickTest::RunTest(const FString&)
{
	using namespace LuvLevelListTestHelpers;
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!TestNotNull(TEXT("editor world"), World))
	{
		return false;
	}
	if (!FApp::CanEverRender())
	{
		AddInfo(TEXT("no renderer (-nullrhi): the pick is not drawn"));
		return true;
	}
	// A 200 cm cube at the origin; Maya's camera 1000 cm away on Maya's +Z
	// looks at it (Y up).
	AStaticMeshActor* Cube = SpawnCube(World, FVector::ZeroVector, 2.0);
	if (!TestNotNull(TEXT("cube"), Cube))
	{
		return false;
	}
	FLuvViewRequest View;
	View.Width = 64;
	View.Height = 64;
	View.Up = LuvCoords::EMayaUp::Y;
	for (int32 I = 0; I < 4; ++I)
	{
		View.CameraWorld[I][I] = 1.0;
	}
	View.CameraWorld[3][2] = 1000.0;
	View.Projection[0][0] = 1.5;
	View.Projection[1][1] = 1.5;
	View.Projection[2][3] = -1.0;
	View.NearClip = 1.0;
	FlushRenderingCommands();

	TArray<FLuvPickHit> Centre = LuvLevelPick::Pick(World, View, FIntRect(30, 30, 34, 34), true, nullptr);
	TestEqual(TEXT("click on the cube: one actor"), Centre.Num(), 1);
	if (Centre.Num() == 1)
	{
		TestTrue(TEXT("the cube"), Centre[0].Actor.Get() == Cube);
		// The cube's face toward the camera is 100 cm from its centre.
		const FVector MayaHit = LuvCoords::PointToMaya(Centre[0].Hit, LuvCoords::EMayaUp::Y);
		TestTrue(TEXT("hit on the near face"), FMath::IsNearlyEqual(MayaHit.Z, 100.0, 5.0));
	}
	// Beside the cube the level's own actors (a sky, a floor) may be hit, as
	// UE's editor viewport selects them; never the cube.
	const TArray<FLuvPickHit> Beside = LuvLevelPick::Pick(World, View, FIntRect(0, 0, 2, 2), true, nullptr);
	TestTrue(TEXT("click beside the cube: not the cube"), Beside.Num() == 0 || Beside[0].Actor.Get() != Cube);
	for (const FLuvPickHit& Hit : Beside)
	{
		AddInfo(FString::Printf(TEXT("beside the cube: %s"), Hit.Actor.IsValid() ? *Hit.Actor->GetActorLabel() : TEXT("?")));
	}
	const TArray<FLuvPickHit> All = LuvLevelPick::Pick(World, View, FIntRect(0, 0, 64, 64), false, nullptr);
	TestTrue(TEXT("marquee over the image: the cube"),
		All.ContainsByPredicate([Cube](const FLuvPickHit& H) { return H.Actor.Get() == Cube; }));

	// Something of Maya's (under the root) in front hides the cube.
	AStaticMeshActor* Front = SpawnCube(World, FVector::ZeroVector, 1.0);
	Front->SetActorLocation(LuvCoords::PointToUE(FVector(0, 0, 400), LuvCoords::EMayaUp::Y));
	FlushRenderingCommands();
	TestEqual(TEXT("Maya's mesh in front: no level actor"),
		LuvLevelPick::Pick(World, View, FIntRect(30, 30, 34, 34), true, Front).Num(), 0);
	World->DestroyActor(Front);
	World->DestroyActor(Cube);
	return true;
}

#endif
