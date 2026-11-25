// Keeps the editor world advancing (Niagara, components that tick in the
// editor) while Maya is connected. See design UE section 2a.
//
// The editor ticks its world fully only while some viewport client of that
// world is in Realtime mode. Two ways to make that true:
//   1  add a realtime override to the level viewports (they keep rendering)
//   2  register an invisible realtime viewport client (nothing renders it)
// Chosen with the console variable luv.WorldAdvance.
#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineBaseTypes.h"

class FEditorViewportClient;

class FLuvWorldAdvance
{
public:
	~FLuvWorldAdvance();

	void Begin();
	void End();

	int32 ActiveMode() const { return Mode; }

	// Editor world ticks seen since Begin(), by kind.
	int32 FullTicks() const { return FullTickCount; }
	int32 TimeOnlyTicks() const { return TimeOnlyTickCount; }

private:
	int32 Mode = 0;
	bool bDebugOverrideAdded = false;
	TUniquePtr<FEditorViewportClient> TickClient;
	FDelegateHandle TickHandle;
	int32 FullTickCount = 0;
	int32 TimeOnlyTickCount = 0;
};
