// LuvMaterialPicker - UE's asset picker for materials, opened from Maya.
//
// Maya sends Command(OpenMaterialPicker, slot) when the user wants to choose
// the UE material of a shading group. The picker shows in a small window on
// top of the other windows (the editor usually sits behind Maya). A double
// click, Enter or the "Use" button picks the selected material: the pick is
// queued as (slot, object path) for the session to send as MaterialPicked,
// and the window closes. Closing the window picks nothing. A second command
// while the window is open retargets it to the new slot.
//
// Game thread only. Without Slate (commandlets, -nullrhi tests) no window is
// made, but the slot / pick logic works the same, so it can be tested.
#pragma once

#include "CoreMinimal.h"
#include "ContentBrowserDelegates.h"

class SWindow;

struct FLuvMaterialPick
{
	uint64 SlotId = 0;
	FString Path;  // object path, e.g. /Game/Materials/M_Wood.M_Wood
};

class FLuvMaterialPicker
{
public:
	// bAllowWindow false keeps the picker headless (tests).
	explicit FLuvMaterialPicker(bool bAllowWindow = true);
	~FLuvMaterialPicker();

	// Opens the picker for a slot, or retargets the open one.
	void Open(uint64 SlotId);
	// Closes the window without picking.
	void Close();
	bool IsOpen() const { return bOpen; }
	uint64 TargetSlot() const { return SlotId; }

	// Picks a material for the current slot and closes. Ignored when closed
	// or when the path is empty. Called by the window, public for tests.
	void Pick(const FString& ObjectPath);

	// Picks made since the last call.
	TArray<FLuvMaterialPick> TakePicks();

private:
	void OpenWindow();
	void UpdateTitle();
	void OnAssetChosen(const FAssetData& Asset);
	void OnWindowClosed(const TSharedRef<SWindow>& Window);

	bool bAllowWindow = true;
	bool bOpen = false;
	uint64 SlotId = 0;
	TArray<FLuvMaterialPick> Picks;
	TSharedPtr<SWindow> Window;
	// Bound by the asset picker: returns its current selection.
	FGetCurrentSelectionDelegate GetSelection;
};
