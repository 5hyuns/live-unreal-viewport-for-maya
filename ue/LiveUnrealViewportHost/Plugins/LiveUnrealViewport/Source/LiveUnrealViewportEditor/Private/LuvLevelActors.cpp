#include "LuvLevelActors.h"

#include "Components/SceneComponent.h"
#include "Editor.h"
#include "Engine/Selection.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "LuvLevelList.h"
#include "LuvLog.h"
#include "ScopedTransaction.h"

#define LOCTEXT_NAMESPACE "LiveUnrealViewport"

// Node error codes for level actors (engine actors use 1 and 3).
namespace
{
constexpr uint32 ErrorNotFound = 4;
constexpr uint32 ErrorNotMovable = 5;
constexpr uint32 ErrorAnimated = 6;

bool IsOurs(const AActor* Actor, const AActor* Root)
{
	for (const AActor* A = Actor; A; A = A->GetAttachParentActor())
	{
		if (A == Root)
		{
			return true;
		}
	}
	return Actor->HasAnyFlags(RF_Transient);
}
}  // namespace

AActor* FLuvLevelActors::FindByGuid(UWorld* World, const FString& Guid)
{
	FGuid Wanted;
	if (!World || !FGuid::Parse(Guid, Wanted))
	{
		return nullptr;
	}
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		if (It->GetActorGuid() == Wanted)
		{
			return *It;
		}
	}
	return nullptr;
}

FString FLuvLevelActors::WhyNotMovable(const AActor* Actor, const AActor* Root)
{
	if (!Actor->GetRootComponent())
	{
		return TEXT("the actor has no root component to place");
	}
	if (IsOurs(Actor, Root))
	{
		return TEXT("the actor is one Live Unreal Viewport shows, not a level actor");
	}
	if (Actor->IsLockLocation())
	{
		return TEXT("the actor's location is locked in UE");
	}
	return FString();
}

TArray<FLuvLevelActorInfo> FLuvLevelActors::Selected(const AActor* Root)
{
	TArray<FLuvLevelActorInfo> Out;
	USelection* Selection = GEditor ? GEditor->GetSelectedActors() : nullptr;
	if (!Selection)
	{
		return Out;
	}
	TArray<AActor*> Actors;
	Selection->GetSelectedObjects<AActor>(Actors);
	for (const AActor* Actor : Actors)
	{
		// A locked actor comes in too; moving it is refused with a message.
		if (!IsValid(Actor) || !Actor->GetRootComponent() || IsOurs(Actor, Root))
		{
			continue;
		}
		Out.Add(FLuvLevelList::Describe(Actor));
	}
	return Out;
}

void FLuvLevelActors::Error(uint64 Id, uint32 Code, const FString& Message, FOut& Out)
{
	bool bAlready = false;
	Reported.Add(FString::Printf(TEXT("%llu|%s"), (unsigned long long)Id, *Message), &bAlready);
	if (!bAlready)
	{
		FLuvNodeError& E = Out.Errors.AddDefaulted_GetRef();
		E.Id = Id;
		E.Code = Code;
		E.Message = Message;
	}
}

void FLuvLevelActors::SetActor(FBinding& Binding, const FTransform& World, double Now)
{
	AActor* Actor = Binding.Actor.Get();
	if (!Actor)
	{
		return;
	}
	if (!Binding.bInDrag)
	{
		// One undo step per drag: the state before the drag is kept by
		// Modify(); the later changes of the drag go in without one.
		const FScopedTransaction Transaction(LOCTEXT("MoveFromMaya", "Move from Maya"));
		Actor->Modify();
		if (USceneComponent* RootComponent = Actor->GetRootComponent())
		{
			RootComponent->Modify();
		}
		Actor->SetActorTransform(World, false, nullptr, ETeleportType::TeleportPhysics);
		Binding.bInDrag = true;
	}
	else
	{
		Actor->SetActorTransform(World, false, nullptr, ETeleportType::TeleportPhysics);
	}
	Actor->PostEditMove(false);
	Binding.ActorWorld = Actor->GetActorTransform();
	Binding.LastChange = Now;
}

void FLuvLevelActors::EndDrag(FBinding& Binding)
{
	if (!Binding.bInDrag)
	{
		return;
	}
	Binding.bInDrag = false;
	if (AActor* Actor = Binding.Actor.Get())
	{
		Actor->PostEditMove(true);  // a Blueprint's construction script runs for the final place
		Actor->MarkPackageDirty();
		Binding.ActorWorld = Actor->GetActorTransform();
		const FVector L = Binding.ActorWorld.GetLocation();
		const FRotator R = Binding.ActorWorld.Rotator();
		const FVector S = Binding.ActorWorld.GetScale3D();
		UE_LOG(LogLiveUnrealViewport, Log, TEXT("level actor '%s' moved from Maya: location %.4f %.4f %.4f rotation %.4f %.4f %.4f scale %.4f %.4f %.4f"),
			*Actor->GetActorLabel(), L.X, L.Y, L.Z, R.Pitch, R.Yaw, R.Roll, S.X, S.Y, S.Z);
	}
}

void FLuvLevelActors::Update(UWorld* World, const TArray<FLuvSceneReplica::FLevelActorNode>& Nodes, const AActor* Root,
	double Now, FOut& Out)
{
	TSet<uint64> Seen;
	// Many nodes to bind (the whole level list): one pass over the level.
	TMap<FString, AActor*> ByGuid;
	int32 Unbound = 0;
	for (const FLuvSceneReplica::FLevelActorNode& Node : Nodes)
	{
		Unbound += Bindings.Contains(Node.Id) ? 0 : 1;
	}
	if (Unbound > 8 && World)
	{
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			ByGuid.Add(It->GetActorGuid().ToString(EGuidFormats::Digits), *It);
		}
	}
	for (const FLuvSceneReplica::FLevelActorNode& Node : Nodes)
	{
		Seen.Add(Node.Id);
		FBinding* Binding = Bindings.Find(Node.Id);
		if (Binding && (Binding->Guid != Node.Guid || !Binding->Actor.IsValid()))
		{
			EndDrag(*Binding);
			Bindings.Remove(Node.Id);
			Binding = nullptr;
		}
		const bool bAnimated = (Node.Flags & luv::protocol::kLevelActorAnimated) != 0;
		if (!Binding)
		{
			AActor* const* Mapped = ByGuid.Find(Node.Guid);
			AActor* Actor = ByGuid.Num() > 0 ? (Mapped ? *Mapped : nullptr) : FindByGuid(World, Node.Guid);
			if (!Actor)
			{
				Error(Node.Id, ErrorNotFound, FString::Printf(TEXT("no actor %s in the open level (%s)"), *Node.Guid,
					Node.Path.IsEmpty() ? TEXT("not loaded, or another level") : *Node.Path), Out);
				continue;
			}
			FBinding& New = Bindings.Add(Node.Id);
			New.Actor = Actor;
			New.Guid = Node.Guid;
			New.NodeWorld = Node.World;
			New.ActorWorld = Actor->GetActorTransform();
			New.bAnimated = bAnimated;
			// The level's place wins: the node goes to the actor. A node
			// already there (made from the level list) hears nothing; an actor
			// that cannot be moved says so when Maya moves it.
			if (!Node.World.Equals(New.ActorWorld, Tolerance))
			{
				Out.Moved.Emplace(Node.Id, New.ActorWorld);
			}
			continue;
		}
		Binding->bAnimated = bAnimated;
		if (Node.World.Equals(Binding->NodeWorld, Tolerance))
		{
			continue;
		}
		Binding->NodeWorld = Node.World;
		AActor* Actor = Binding->Actor.Get();
		if (Node.World.Equals(Actor->GetActorTransform(), Tolerance))
		{
			continue;  // Maya took the actor's place (after a LevelActorMoved)
		}
		if (bAnimated)
		{
			Error(Node.Id, ErrorAnimated, TEXT("the node's placement is keyed; the level actor is not moved"), Out);
			continue;
		}
		const FString Why = WhyNotMovable(Actor, Root);
		if (!Why.IsEmpty())
		{
			Error(Node.Id, ErrorNotMovable, Why, Out);
			continue;
		}
		SetActor(*Binding, Node.World, Now);
	}
	for (auto It = Bindings.CreateIterator(); It; ++It)
	{
		if (!Seen.Contains(It.Key()))
		{
			EndDrag(It.Value());  // the actor stays where it is
			It.RemoveCurrent();
		}
	}
}

void FLuvLevelActors::Tick(double Now, FOut& Out)
{
	for (TPair<uint64, FBinding>& Pair : Bindings)
	{
		FBinding& Binding = Pair.Value;
		if (Binding.bInDrag && Now - Binding.LastChange >= DragPause)
		{
			EndDrag(Binding);
		}
		const AActor* Actor = Binding.Actor.Get();
		if (!Actor || Binding.bInDrag)
		{
			continue;
		}
		const FTransform Current = Actor->GetActorTransform();
		if (!Current.Equals(Binding.ActorWorld, Tolerance))
		{
			// Placed in UE (moved, undone): the node follows.
			Binding.ActorWorld = Current;
			Out.Moved.Emplace(Pair.Key, Current);
		}
	}
}

void FLuvLevelActors::Reset()
{
	for (TPair<uint64, FBinding>& Pair : Bindings)
	{
		EndDrag(Pair.Value);
	}
	Bindings.Empty();
	Reported.Empty();
}

#undef LOCTEXT_NAMESPACE
