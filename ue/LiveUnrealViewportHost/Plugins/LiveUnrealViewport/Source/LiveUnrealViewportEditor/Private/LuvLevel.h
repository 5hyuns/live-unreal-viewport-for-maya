// LuvLevel - opens the level Maya asks for (Maya's -loadLevel and the level
// stored in the scene's luvSettings node). Game thread only.
//
// Maya sends the level path with every full sync, so a request for the level
// that is already open does nothing. Before another level opens, the editor
// asks to save changed packages as it does for File > Open Level; when that
// is cancelled the current level stays.
#pragma once

#include "CoreMinimal.h"

class UWorld;

struct FLuvLevelResult
{
	enum class EOutcome : uint8 { AlreadyOpen, Loaded, Failed };
	EOutcome Outcome = EOutcome::Failed;
	FString Message;  // for the Maya log (info for AlreadyOpen/Loaded, warning for Failed)
};

namespace LuvLevel
{
// Accepts a package name (/Game/Maps/Stage) or an object path
// (/Game/Maps/Stage.Stage). Returns an empty string when Path is not a valid
// long package name.
FString ToPackageName(const FString& Path);

// True when World's persistent level comes from PackageName.
bool IsOpen(const UWorld* World, const FString& PackageName);

// Checks the path, then opens the level unless it is open already.
// BeforeLoad runs right before the level is replaced (the caller drops its
// references to the old world there).
FLuvLevelResult Load(const FString& Path, UWorld* Current, TFunctionRef<void()> BeforeLoad);
}  // namespace LuvLevel
