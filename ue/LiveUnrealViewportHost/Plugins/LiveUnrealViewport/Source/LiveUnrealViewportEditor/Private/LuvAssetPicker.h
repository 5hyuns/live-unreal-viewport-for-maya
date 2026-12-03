// LuvAssetPicker - UE's asset picker, opened from Maya.
//
// Maya sends Command(OpenMaterialPicker, slot) to choose the UE material of a
// shading group, and Command(OpenAssetPicker, pick id, kind) to choose a
// level, a texture or an Engine Actor asset. The picker shows the assets of
// that kind in a small window on top of the other windows (the editor
// usually sits behind Maya). A double click, Enter or the "Use" button picks
// the selected asset: the pick is queued as (kind, target, object path) for
// the session to send as MaterialPicked or AssetPicked, and the window
// closes. Closing the window picks nothing. A second command while the
// window is open retargets it (and shows the new kind's assets).
//
// Game thread only. Without Slate (commandlets, -nullrhi tests) no window is
// made, but the target / pick logic works the same, so it can be tested.
#pragma once

#include "CoreMinimal.h"
#include "ContentBrowserDelegates.h"

class SWindow;

enum class ELuvAssetKind : uint8
{
	Material,     // UMaterialInterface
	Level,        // UWorld
	Texture,      // UTexture
	EngineActor,  // static or skeletal mesh, Niagara system or Blueprint
	MayaMaterial, // UMaterialInterface for Maya's pick id (answered as AssetPicked)
};

// The kind a protocol kAssetKind* word names; false for any other word.
bool LuvAssetKindFromName(const FString& Name, ELuvAssetKind& OutKind);

struct FLuvAssetPick
{
	ELuvAssetKind Kind = ELuvAssetKind::Material;
	uint64 TargetId = 0;  // the material slot, or Maya's pick id
	FString Path;         // object path, e.g. /Game/Materials/M_Wood.M_Wood
};

class FLuvAssetPicker
{
public:
	// bAllowWindow false keeps the picker headless (tests).
	explicit FLuvAssetPicker(bool bAllowWindow = true);
	~FLuvAssetPicker();

	// Opens the picker for a target, or retargets the open one.
	void Open(uint64 TargetId, ELuvAssetKind Kind = ELuvAssetKind::Material);
	// Closes the window without picking.
	void Close();
	bool IsOpen() const { return bOpen; }
	uint64 Target() const { return TargetId; }
	ELuvAssetKind Kind() const { return CurrentKind; }

	// Picks an asset for the current target and closes. Ignored when closed
	// or when the path is empty. Called by the window, public for tests.
	void Pick(const FString& ObjectPath);

	// Picks made since the last call.
	TArray<FLuvAssetPick> TakePicks();

private:
	void OpenWindow();
	void UpdateTitle();
	void OnAssetChosen(const FAssetData& Asset);
	void OnWindowClosed(const TSharedRef<SWindow>& Window);

	bool bAllowWindow = true;
	bool bOpen = false;
	uint64 TargetId = 0;
	ELuvAssetKind CurrentKind = ELuvAssetKind::Material;
	TArray<FLuvAssetPick> Picks;
	TSharedPtr<SWindow> Window;
	// Bound by the asset picker: returns its current selection.
	FGetCurrentSelectionDelegate GetSelection;
};
