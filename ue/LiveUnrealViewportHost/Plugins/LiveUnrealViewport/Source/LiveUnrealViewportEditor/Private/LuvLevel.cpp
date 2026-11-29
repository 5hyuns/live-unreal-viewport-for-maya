#include "LuvLevel.h"

#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "FileHelpers.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"

namespace LuvLevel
{
namespace
{
FString StripObjectName(const FString& Path)
{
	FString Name = Path.TrimStartAndEnd();
	int32 Dot = INDEX_NONE;
	if (Name.FindChar(TEXT('.'), Dot))
	{
		Name.LeftInline(Dot);
	}
	return Name;
}
}  // namespace

FString ToPackageName(const FString& Path)
{
	const FString Name = StripObjectName(Path);
	if (Name.IsEmpty() || !FPackageName::IsValidLongPackageName(Name))
	{
		return FString();
	}
	return Name;
}

bool IsOpen(const UWorld* World, const FString& PackageName)
{
	if (!World || !World->PersistentLevel)
	{
		return false;
	}
	const UPackage* Package = World->PersistentLevel->GetOutermost();
	return Package && Package->GetName().Equals(PackageName, ESearchCase::IgnoreCase);
}

FLuvLevelResult Load(const FString& Path, UWorld* Current, TFunctionRef<void()> BeforeLoad)
{
	FLuvLevelResult Result;
	// Checked before the path rules: an unsaved level (/Temp/...) is open
	// but has no valid long package name.
	const FString Stripped = StripObjectName(Path);
	if (!Stripped.IsEmpty() && IsOpen(Current, Stripped))
	{
		Result.Outcome = FLuvLevelResult::EOutcome::AlreadyOpen;
		Result.Message = FString::Printf(TEXT("level %s is already open"), *Stripped);
		return Result;
	}
	const FString PackageName = ToPackageName(Path);
	if (PackageName.IsEmpty())
	{
		Result.Message = FString::Printf(TEXT("level '%s' is not a valid package path; use a path such as /Game/Maps/MyLevel, or Pick in UE"), *Path);
		return Result;
	}
	FString Filename;
	if (!FPackageName::DoesPackageExist(PackageName, &Filename))
	{
		Result.Message = FString::Printf(TEXT("level %s was not found; check the path, or use Pick in UE"), *PackageName);
		return Result;
	}
	if (!Filename.EndsWith(FPackageName::GetMapPackageExtension(), ESearchCase::IgnoreCase))
	{
		Result.Message = FString::Printf(TEXT("%s is not a level; choose a level asset (Pick in UE)"), *PackageName);
		return Result;
	}
	const bool bPromptUserToSave = true;
	const bool bSaveMapPackages = true;
	const bool bSaveContentPackages = true;
	if (!FEditorFileUtils::SaveDirtyPackages(bPromptUserToSave, bSaveMapPackages, bSaveContentPackages))
	{
		Result.Message = FString::Printf(TEXT("opening level %s was cancelled"), *PackageName);
		return Result;
	}
	BeforeLoad();
	FEditorFileUtils::LoadMap(Filename, false, true);
	const UWorld* Loaded = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!IsOpen(Loaded, PackageName))
	{
		Result.Message = FString::Printf(TEXT("level %s could not be opened; see UE's Output Log"), *PackageName);
		return Result;
	}
	Result.Outcome = FLuvLevelResult::EOutcome::Loaded;
	Result.Message = FString::Printf(TEXT("opened level %s"), *PackageName);
	return Result;
}
}  // namespace LuvLevel
