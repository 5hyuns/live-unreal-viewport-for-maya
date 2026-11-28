// Automation tests for level actors moved from Maya (FLuvLevelActors): binding
// by GUID, one undo step per drag, UE's own moves told to Maya, refusals.
// Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.LevelActors" -testexit="Automation Test Queue Empty"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "LuvCoords.h"
#include "LuvLevelActors.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace LuvLevelActorsTestHelpers
{
FLuvSceneReplica::FLevelActorNode Node(const FString& Guid, const FVector& Location, uint32 Flags = 0)
{
	FLuvSceneReplica::FLevelActorNode N;
	N.Id = 7;
	N.Guid = Guid;
	N.Flags = Flags;
	N.World = FTransform(FRotator(0.0, 30.0, 0.0), Location, FVector(1.0, 2.0, 1.0));
	return N;
}

const FTransform* MovedOf(const FLuvLevelActors::FOut& Out, uint64 Id)
{
	for (const TPair<uint64, FTransform>& M : Out.Moved)
	{
		if (M.Key == Id)
		{
			return &M.Value;
		}
	}
	return nullptr;
}
}  // namespace LuvLevelActorsTestHelpers

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLevelActorsDragTest, "LiveUnrealViewport.LevelActors.DragIsOneUndo", LUV_TEST_FLAGS)
bool FLuvLevelActorsDragTest::RunTest(const FString&)
{
	using namespace LuvLevelActorsTestHelpers;
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!TestNotNull(TEXT("editor world"), World))
	{
		return false;
	}
	AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(FVector::ZeroVector, FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("actor"), Actor))
	{
		return false;
	}
	Actor->GetRootComponent()->SetMobility(EComponentMobility::Movable);
	const FString Guid = Actor->GetActorGuid().ToString(EGuidFormats::Digits);
	TestEqual(TEXT("GUID digits"), Guid.Len(), 32);
	TestTrue(TEXT("found by GUID"), FLuvLevelActors::FindByGuid(World, Guid) == Actor);

	FLuvLevelActors Level;
	FLuvLevelActors::FOut Out;
	// Bound: the node goes to the actor; the actor stays.
	Level.Update(World, {Node(Guid, FVector(500, 0, 0))}, nullptr, 0.0, Out);
	TestEqual(TEXT("bound"), Level.NumBound(), 1);
	const FTransform* Placed = MovedOf(Out, 7);
	TestTrue(TEXT("node told the actor's place"), Placed && Placed->GetLocation().Equals(FVector::ZeroVector, 1e-6));
	TestTrue(TEXT("actor stays when bound"), Actor->GetActorLocation().Equals(FVector::ZeroVector, 1e-6));

	// One drag: three changes close together.
	for (int32 Step = 1; Step <= 3; ++Step)
	{
		FLuvLevelActors::FOut DragOut;
		Level.Update(World, {Node(Guid, FVector(100.0 * Step, 0, 0))}, nullptr, 0.1 * Step, DragOut);
		TestEqual(TEXT("no errors"), DragOut.Errors.Num(), 0);
	}
	TestTrue(TEXT("actor at the drag's end"), Actor->GetActorLocation().Equals(FVector(300, 0, 0), 1e-3));
	TestTrue(TEXT("actor turned"), Actor->GetActorRotation().Equals(FRotator(0.0, 30.0, 0.0), 1e-3));
	TestTrue(TEXT("actor scaled"), Actor->GetActorScale3D().Equals(FVector(1.0, 2.0, 1.0), 1e-6));
	FLuvLevelActors::FOut TickOut;
	Level.Tick(2.0, TickOut);  // the pause ends the drag
	TestEqual(TEXT("own move not echoed"), TickOut.Moved.Num(), 0);

	// UE's Ctrl+Z: the actor goes back to where the drag began, and Maya hears of it.
	TestTrue(TEXT("undo"), GEditor->UndoTransaction());
	TestTrue(TEXT("one undo undoes the drag"), Actor->GetActorLocation().Equals(FVector::ZeroVector, 1e-3));
	FLuvLevelActors::FOut UndoOut;
	Level.Tick(2.1, UndoOut);
	const FTransform* Back = MovedOf(UndoOut, 7);
	TestTrue(TEXT("undo told to Maya"), Back && Back->GetLocation().Equals(FVector::ZeroVector, 1e-3));
	TestTrue(TEXT("redo"), GEditor->RedoTransaction());
	TestTrue(TEXT("redo puts the drag's end back"), Actor->GetActorLocation().Equals(FVector(300, 0, 0), 1e-3));

	// Maya following UE's place is no new move.
	FLuvLevelActors::FOut EchoOut;
	Level.Tick(2.2, EchoOut);
	const int32 Transactions = GEditor->Trans->GetQueueLength();
	Level.Update(World, {Node(Guid, FVector(300, 0, 0))}, nullptr, 3.0, EchoOut);
	TestEqual(TEXT("echo makes no undo step"), GEditor->Trans->GetQueueLength(), Transactions);

	// A keyed node does not move the actor.
	FLuvLevelActors::FOut KeyedOut;
	Level.Update(World, {Node(Guid, FVector(900, 0, 0), luv::protocol::kLevelActorAnimated)}, nullptr, 4.0, KeyedOut);
	TestEqual(TEXT("keyed: one error"), KeyedOut.Errors.Num(), 1);
	TestTrue(TEXT("keyed: actor stays"), Actor->GetActorLocation().Equals(FVector(300, 0, 0), 1e-3));

	// A locked actor is not moved.
	Actor->SetLockLocation(true);
	FLuvLevelActors::FOut LockedOut;
	Level.Update(World, {Node(Guid, FVector(800, 0, 0))}, nullptr, 5.0, LockedOut);
	TestEqual(TEXT("locked: one error"), LockedOut.Errors.Num(), 1);
	TestTrue(TEXT("locked: actor stays"), Actor->GetActorLocation().Equals(FVector(300, 0, 0), 1e-3));
	Actor->SetLockLocation(false);

	// The node goes away: the actor stays where it is.
	FLuvLevelActors::FOut GoneOut;
	Level.Update(World, {}, nullptr, 6.0, GoneOut);
	TestEqual(TEXT("unbound"), Level.NumBound(), 0);
	TestTrue(TEXT("actor kept"), IsValid(Actor) && Actor->GetActorLocation().Equals(FVector(300, 0, 0), 1e-3));

	// A GUID not in the level.
	FLuvLevelActors::FOut MissingOut;
	Level.Update(World, {Node(TEXT("0123456789ABCDEF0123456789ABCDEF"), FVector::ZeroVector)}, nullptr, 7.0, MissingOut);
	TestEqual(TEXT("missing: one error"), MissingOut.Errors.Num(), 1);
	TestEqual(TEXT("missing: not bound"), Level.NumBound(), 0);

	World->DestroyActor(Actor);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLevelActorsSaveTest, "LiveUnrealViewport.LevelActors.SaveMovedActors", LUV_TEST_FLAGS)
bool FLuvLevelActorsSaveTest::RunTest(const FString&)
{
	using namespace LuvLevelActorsTestHelpers;
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!TestNotNull(TEXT("editor world"), World))
	{
		return false;
	}
	FLuvLevelActors::ForgetMoved();
	AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(FVector::ZeroVector, FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("actor"), Actor))
	{
		return false;
	}
	Actor->GetRootComponent()->SetMobility(EComponentMobility::Movable);
	const FString Guid = Actor->GetActorGuid().ToString(EGuidFormats::Digits);
	FLuvLevelActors Level;
	FLuvLevelActors::FOut Out;
	Level.Update(World, {Node(Guid, FVector::ZeroVector)}, nullptr, 0.0, Out);  // bound: not a move
	TestEqual(TEXT("binding is not a move"), FLuvLevelActors::NumMovedUnsaved(), 0);
	Level.Update(World, {Node(Guid, FVector(200, 0, 0))}, nullptr, 0.1, Out);
	Level.Update(World, {Node(Guid, FVector(250, 0, 0))}, nullptr, 0.2, Out);
	TestEqual(TEXT("one actor moved from Maya"), FLuvLevelActors::NumMovedUnsaved(), 1);
	Level.Reset();  // a disconnect keeps the list
	TestEqual(TEXT("kept after a disconnect"), FLuvLevelActors::NumMovedUnsaved(), 1);

	// The test editor's level was never saved: nothing is written, no dialog,
	// and the actor waits for the next save.
	const UPackage* Package = Actor->GetPackage();
	TestTrue(TEXT("level dirty after the move"), Package && Package->IsDirty());
	const FLuvLevelActors::FSaveResult Unsaved = FLuvLevelActors::SaveMoved();
	TestEqual(TEXT("unsaved level: none saved"), Unsaved.Saved.Num(), 0);
	TestEqual(TEXT("unsaved level: one failed"), Unsaved.Failed, 1);
	TestTrue(TEXT("unsaved level: says why"),
		Unsaved.Messages.Num() == 1 && Unsaved.Messages[0].Contains(TEXT("never saved")));
	TestEqual(TEXT("still waiting"), FLuvLevelActors::NumMovedUnsaved(), 1);

	// A deleted actor leaves the list without a message.
	World->DestroyActor(Actor);
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	const FLuvLevelActors::FSaveResult Gone = FLuvLevelActors::SaveMoved();
	TestEqual(TEXT("deleted: none saved"), Gone.Saved.Num(), 0);
	TestEqual(TEXT("deleted: none failed"), Gone.Failed, 0);
	TestEqual(TEXT("deleted: list empty"), FLuvLevelActors::NumMovedUnsaved(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLevelActorsMatrixTest, "LiveUnrealViewport.LevelActors.MatrixToMaya", LUV_TEST_FLAGS)
bool FLuvLevelActorsMatrixTest::RunTest(const FString&)
{
	const FTransform T(FRotator(10.0, 20.0, 30.0), FVector(1, 2, 3), FVector(1, 2, 3));
	for (LuvCoords::EMayaUp Up : {LuvCoords::EMayaUp::Y, LuvCoords::EMayaUp::Z})
	{
		double Maya[4][4];
		LuvCoords::MatrixToMaya(T.ToMatrixWithScale(), Up, Maya);
		TestTrue(TEXT("round trip"), LuvCoords::MatrixToUE(Maya, Up).Equals(T.ToMatrixWithScale(), 1e-9));
		const FVector P = LuvCoords::PointToMaya(FVector(1, 2, 3), Up);
		TestTrue(TEXT("translation row"), FVector(Maya[3][0], Maya[3][1], Maya[3][2]).Equals(P, 1e-9));
	}
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS
