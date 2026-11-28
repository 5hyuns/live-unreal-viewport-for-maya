// LuvLevelList - the open level's actors as UE's outliner lists them, for
// Maya's |UE_Level group. Once Maya asks, every listed actor is told once,
// then the list is compared with the level twice a second: actors added,
// renamed or moved to another outliner folder are told again, deleted ones
// (or those of an unloaded level) are told gone. Game thread only.
#pragma once

#include "CoreMinimal.h"
#include "LuvLevelActors.h"

class AActor;
class UWorld;

class FLuvLevelList
{
public:
	// How often the level is compared with what Maya was told (seconds).
	static constexpr double ScanPeriod = 0.5;

	struct FOut
	{
		TArray<FLuvLevelActorInfo> Upserts;  // new, renamed or in another folder
		TArray<FString> Removed;             // GUIDs
		int32 ListDone = -1;                 // >= 0: the full list is complete, this many actors
		bool IsEmpty() const { return Upserts.Num() == 0 && Removed.Num() == 0 && ListDone < 0; }
	};

	// Maya asked for the list: everything is told again with the next Tick.
	void Start();
	// Maya went away.
	void Stop();
	bool IsActive() const { return bActive; }

	// Compares the level with what Maya was told (at most every ScanPeriod,
	// right away after Start).
	void Tick(UWorld* World, const AActor* Root, double Now, FOut& Out);

	// Whether UE's outliner lists the actor and Maya can place it (a root
	// component; not one of Root's).
	static bool IsListed(const AActor* Actor, const AActor* Root);
	static FLuvLevelActorInfo Describe(const AActor* Actor);

private:
	struct FKnown
	{
		FString Label;
		FString Folder;
	};
	bool bActive = false;
	bool bFullPending = false;
	double NextScan = 0.0;
	TMap<FString, FKnown> Known;  // GUID -> what Maya was told
};
