#include "LuvLevelList.h"

#include "ActorEditorUtils.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/WorldSettings.h"

bool FLuvLevelList::IsListed(const AActor* Actor, const AActor* Root)
{
	if (!IsValid(Actor) || Actor->HasAnyFlags(RF_Transient) || !Actor->GetRootComponent() ||
		!Actor->IsListedInSceneOutliner() || !Actor->IsEditable() || Actor->IsA<AWorldSettings>() ||
		FActorEditorUtils::IsABuilderBrush(Actor))
	{
		return false;
	}
	for (const AActor* A = Actor; A; A = A->GetAttachParentActor())
	{
		if (A == Root)
		{
			return false;
		}
	}
	return true;
}

FLuvLevelActorInfo FLuvLevelList::Describe(const AActor* Actor)
{
	FLuvLevelActorInfo Info;
	Info.Guid = Actor->GetActorGuid().ToString(EGuidFormats::Digits);
	Info.Label = Actor->GetActorLabel();
	Info.Path = Actor->GetPathName();
	const FName Folder = Actor->GetFolderPath();
	Info.Folder = Folder.IsNone() ? FString() : Folder.ToString();
	Info.World = Actor->GetActorTransform();
	Info.LocalBounds = Actor->CalculateComponentsBoundingBoxInLocalSpace(true, false);
	return Info;
}

void FLuvLevelList::Start()
{
	bActive = true;
	bFullPending = true;
	Known.Reset();
	NextScan = 0.0;
}

void FLuvLevelList::Stop()
{
	bActive = false;
	bFullPending = false;
	Known.Reset();
}

void FLuvLevelList::Tick(UWorld* World, const AActor* Root, double Now, FOut& Out)
{
	if (!bActive || !World || Now < NextScan)
	{
		return;
	}
	NextScan = Now + ScanPeriod;
	TSet<FString> Present;
	Present.Reserve(Known.Num());
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		const AActor* Actor = *It;
		if (!IsListed(Actor, Root))
		{
			continue;
		}
		const FString Guid = Actor->GetActorGuid().ToString(EGuidFormats::Digits);
		Present.Add(Guid);
		const FName FolderName = Actor->GetFolderPath();
		const FString Folder = FolderName.IsNone() ? FString() : FolderName.ToString();
		const FString Label = Actor->GetActorLabel();
		FKnown* Told = Known.Find(Guid);
		if (Told && Told->Label == Label && Told->Folder == Folder)
		{
			continue;
		}
		Out.Upserts.Add(Describe(Actor));
		Known.Add(Guid, FKnown{Label, Folder});
	}
	for (auto It = Known.CreateIterator(); It; ++It)
	{
		if (!Present.Contains(It.Key()))
		{
			Out.Removed.Add(It.Key());
			It.RemoveCurrent();
		}
	}
	if (bFullPending)
	{
		bFullPending = false;
		Out.ListDone = Known.Num();
	}
}
