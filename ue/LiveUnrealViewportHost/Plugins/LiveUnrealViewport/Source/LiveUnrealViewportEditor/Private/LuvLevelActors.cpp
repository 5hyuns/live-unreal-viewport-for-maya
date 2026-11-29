#include "LuvLevelActors.h"

#include "Components/SceneComponent.h"
#include "Editor.h"
#include "Engine/Selection.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "LuvLevelList.h"
#include "LuvLog.h"
#include "LuvSession.h"
#include "ScopedTransaction.h"

#define LOCTEXT_NAMESPACE "LiveUnrealViewport"

// Node error codes for level actors (engine actors use 1 and 3).
namespace
{
constexpr uint32 ErrorNotFound = 4;
constexpr uint32 ErrorNotMovable = 5;
constexpr uint32 ErrorAnimated = 6;

// An actor moved from Maya and not saved since, and whether its package held
// unsaved changes before Maya first moved it.
struct FMovedActor
{
	TWeakObjectPtr<AActor> Actor;
	bool bPackageWasDirty = false;
};

TMap<FString, FMovedActor>& MovedActors()  // by GUID
{
	static TMap<FString, FMovedActor> Moved;
	return Moved;
}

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
		if (!MovedActors().Contains(Binding.Guid))
		{
			UPackage* Package = Actor->GetPackage();
			MovedActors().Add(Binding.Guid, FMovedActor{Actor, Package && Package->IsDirty()});
		}
		// One undo step per drag: the state before the drag is kept by
		// Modify(); the later changes of the drag go in without one.
		const FScopedTransaction Transaction(FText::Format(LOCTEXT("MoveFromClient", "Move from {0}"), FText::FromString(LuvClientName())));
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

int32 FLuvLevelActors::NumMovedUnsaved()
{
	return MovedActors().Num();
}

void FLuvLevelActors::ForgetMoved()
{
	MovedActors().Empty();
}

FLuvLevelActors::FSaveResult FLuvLevelActors::SaveMoved()
{
	const double Start = FPlatformTime::Seconds();
	FSaveResult Result;
	// Packages to save, and whether one held other unsaved changes.
	TArray<UPackage*> Packages;
	TMap<UPackage*, bool> OtherChanges;
	TMap<UPackage*, TArray<FString>> GuidsOf;
	TArray<FString> Done;  // GUIDs that leave the list
	for (const TPair<FString, FMovedActor>& Entry : MovedActors())
	{
		AActor* Actor = Entry.Value.Actor.Get();
		UPackage* Package = Actor ? Actor->GetPackage() : nullptr;
		if (!Package || !Package->IsDirty())
		{
			Done.Add(Entry.Key);  // gone, or saved in UE already
			continue;
		}
		if (!GuidsOf.Contains(Package))
		{
			Packages.Add(Package);
		}
		GuidsOf.FindOrAdd(Package).Add(Entry.Key);
		// Another actor's own package never holds other changes; a level's
		// package holds every unsaved edit of its actors.
		bool& Other = OtherChanges.FindOrAdd(Package);
		Other |= Entry.Value.bPackageWasDirty && !Actor->IsPackageExternal();
	}
	TArray<UPackage*> ToSave;
	for (UPackage* Package : Packages)
	{
		const FString Name = Package->GetName();
		FString File;
		const FString& Extension =
			Package->ContainsMap() ? FPackageName::GetMapPackageExtension() : FPackageName::GetAssetPackageExtension();
		if (FPackageName::IsTempPackage(Name) || !FPackageName::TryConvertLongPackageNameToFilename(Name, File, Extension))
		{
			Result.Messages.Add(Name + TEXT(": the level was never saved; save it in UE first"));
			++Result.Failed;
			continue;
		}
		if (IFileManager::Get().FileExists(*File) && IFileManager::Get().IsReadOnly(*File))
		{
			Result.Messages.Add(Name + TEXT(": the file is read-only (check it out in source control, or make it writable)"));
			++Result.Failed;
			continue;
		}
		ToSave.Add(Package);
	}
	if (ToSave.Num() > 0)
	{
		TArray<UPackage*> FailedPackages;
		FEditorFileUtils::FPromptForCheckoutAndSaveParams Params;
		Params.bCheckDirty = true;
		Params.bPromptToSave = false;
		Params.bAlreadyCheckedOut = true;  // checked above; no source control dialog
		Params.bCanBeDeclined = false;
		Params.bIsExplicitSave = true;
		Params.OutFailedPackages = &FailedPackages;
		FEditorFileUtils::PromptForCheckoutAndSave(ToSave, Params);
		for (UPackage* Package : ToSave)
		{
			const FString Name = Package->GetName();
			if (FailedPackages.Contains(Package) || Package->IsDirty())
			{
				Result.Messages.Add(Name + TEXT(": UE could not save it (see UE's output log)"));
				++Result.Failed;
				continue;
			}
			Result.Saved.Add(Name);
			Done.Append(GuidsOf.FindRef(Package));
			if (OtherChanges.FindRef(Package))
			{
				Result.Messages.Add(Name + TEXT(": the level had other unsaved changes; they were saved too"));
			}
		}
	}
	for (const FString& Guid : Done)
	{
		MovedActors().Remove(Guid);
	}
	Result.Seconds = FPlatformTime::Seconds() - Start;
	UE_LOG(LogLiveUnrealViewport, Log, TEXT("saved with Maya's scene: %d package(s), %d not saved, %.0f ms%s%s"),
		Result.Saved.Num(), Result.Failed, Result.Seconds * 1000.0, Result.Saved.Num() ? TEXT(": ") : TEXT(""),
		*FString::Join(Result.Saved, TEXT(", ")));
	return Result;
}

#undef LOCTEXT_NAMESPACE
