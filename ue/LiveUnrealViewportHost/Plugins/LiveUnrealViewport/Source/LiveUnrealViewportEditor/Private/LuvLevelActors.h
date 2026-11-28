// LuvLevelActors - actors of the open level that Maya moves through its
// luvLevelActor nodes. A node is bound to its actor by the actor's GUID; when
// bound, the node is told where the actor is (the level's place wins).
// Afterwards a change of the node's placement moves the actor in the level:
// the first change of a drag opens one undo step (UE's Ctrl+Z puts the actor
// back where the drag began) and a drag ends after a short pause. A change
// made in UE (a move, an undo) is told to Maya. The actor is never destroyed
// and stays where it is when its node goes away. Game thread only.
//
// The actors moved from Maya are remembered for as long as the editor runs
// (connections come and go): SaveMoved() saves their packages when Maya's
// scene is saved.
#pragma once

#include "CoreMinimal.h"
#include "LuvCoords.h"
#include "LuvEngineActors.h"
#include "LuvSceneReplica.h"

class AActor;
class UWorld;

// One level actor, for a LevelActorInfo event.
struct FLuvLevelActorInfo
{
	FString Guid;
	FString Label;
	FString Path;
	FString Folder;  // outliner folder ("Lighting/Sky"), empty at the top
	FTransform World;
	FBox LocalBounds = FBox(ForceInit);  // in the actor's own space; invalid = no bounds
};

class FLuvLevelActors
{
public:
	// What SaveMoved() did: the packages saved, the messages for Maya (a
	// package not saved and why, other changes saved with one) and how many
	// packages were not saved.
	struct FSaveResult
	{
		TArray<FString> Saved;
		TArray<FString> Messages;
		int32 Failed = 0;
		double Seconds = 0.0;
	};

	// What Maya should hear: nodes to place (UE world transform) and node errors.
	struct FOut
	{
		TArray<TPair<uint64, FTransform>> Moved;
		TArray<FLuvNodeError> Errors;
		bool IsEmpty() const { return Moved.Num() == 0 && Errors.Num() == 0; }
	};

	// A pause this long (seconds) after Maya's last change ends a drag.
	static constexpr double DragPause = 0.5;
	// Placements closer than this (cm, and as FTransform::Equals) are the same.
	static constexpr double Tolerance = 1e-3;

	// After the replica applied a request: binds new nodes, moves actors whose
	// node moved, forgets nodes that are gone. Now = FPlatformTime::Seconds().
	void Update(UWorld* World, const TArray<FLuvSceneReplica::FLevelActorNode>& Nodes, const AActor* Root, double Now,
		FOut& Out);

	// Every editor tick: ends drags after the pause and tells Maya about
	// actors placed in UE.
	void Tick(double Now, FOut& Out);

	// Ends open drags and forgets every binding (disconnect, full sync).
	void Reset();

	int32 NumBound() const { return Bindings.Num(); }

	// Saves the packages of the actors moved from Maya that hold unsaved
	// changes: the actor's own package in a level with one file per actor,
	// the level's package otherwise. Read-only files and levels never saved
	// are not saved (no dialog); their actors stay on the list for the next
	// save, the saved ones leave it.
	static FSaveResult SaveMoved();
	// How many actors moved from Maya wait for a save (tests).
	static int32 NumMovedUnsaved();
	static void ForgetMoved();

	// The actors selected in UE's editor that a node may stand for (level
	// actors with a root component; not the replica's own).
	static TArray<FLuvLevelActorInfo> Selected(const AActor* Root);

	// The level actor with this GUID (FGuid::ToString() digits), or null.
	static AActor* FindByGuid(UWorld* World, const FString& Guid);

	// Why this actor cannot be moved from Maya, or empty when it can.
	static FString WhyNotMovable(const AActor* Actor, const AActor* Root);

private:
	struct FBinding
	{
		TWeakObjectPtr<AActor> Actor;
		FString Guid;
		FTransform NodeWorld;    // the node's placement last seen
		FTransform ActorWorld;   // the actor's placement last set or told to Maya
		bool bAnimated = false;
		bool bInDrag = false;
		double LastChange = 0.0;  // of Maya's, in this drag
	};

	void SetActor(FBinding& Binding, const FTransform& World, double Now);
	void EndDrag(FBinding& Binding);
	void Error(uint64 Id, uint32 Code, const FString& Message, FOut& Out);

	TMap<uint64, FBinding> Bindings;
	TSet<FString> Reported;  // "id|message" already sent
};
