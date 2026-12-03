// LuvMaterialSlots - the UE material of each Maya shading group (slot):
// loads the material a slot names, sets the slot's parameter values on an
// instance of it, and collects what Maya should hear about it (MaterialInfo,
// errors, warnings). Game thread only.
#pragma once

#include <atomic>

#include "CoreMinimal.h"
#include "LuvFileTextures.h"
#include "LuvProtocolInclude.h"
#include "UObject/GCObject.h"

class UMaterialInstanceConstant;
class UTexture;
class UTexture2D;
class UMaterialInstanceDynamic;
class UMaterialInterface;

// One parameter value. Scalar uses Value.R, Switch uses Value.R != 0,
// Texture uses Text (a UE asset path, or an absolute path of an image file
// on disk, which is read into a transient texture).
struct FLuvParam
{
	FName Name;
	luv::protocol::ParamKind Kind = luv::protocol::ParamKind::Scalar;
	FLinearColor Value = FLinearColor::Transparent;
	FString Text;
};

// What a slot's material load gave: sent to Maya as a MaterialInfo event.
struct FLuvMaterialInfo
{
	uint64 SlotId = 0;
	luv::protocol::MaterialLoad Result = luv::protocol::MaterialLoad::Ok;
	FString Path;
	TArray<FLuvParam> Params;  // the material's parameters with their defaults (Ok only)
};

// The object paths of the material and material instance assets under a
// content folder ("" = /Game), subfolders too, sorted: the answer to
// Command(ListMaterials).
TArray<FString> LuvListMaterials(const FString& Folder);

// Sends UE's material list to Maya again when material or material instance
// assets are added, removed or renamed while Maya is connected, once the
// changes have been quiet for kQuietSeconds, so Maya's automatic match
// follows materials made or renamed in UE.
class FLuvMaterialListWatch
{
public:
	static constexpr double kQuietSeconds = 0.5;

	~FLuvMaterialListWatch() { Stop(); }
	void Start();  // listens to the asset registry
	void Stop();   // stops listening and forgets the folder

	// The list just sent to Maya for Folder.
	void Answered(const FString& Folder, const FString& Paths);
	// A material asset changed at Now (FPlatformTime::Seconds()).
	void Changed(double Now);
	// True once when the list of the folder Maya last asked for should be
	// built again (Folder gets it): a change, then kQuietSeconds of quiet.
	bool Due(double Now, FString& Folder);
	// The list last sent; a rebuilt list goes out only when it differs.
	const FString& LastPaths() const { return Paths; }

	static bool IsMaterialClass(const FTopLevelAssetPath& Class);

private:
	void OnAsset(const FAssetData& Asset);

	FString Folder;  // "" is /Game
	FString Paths;
	bool bAnswered = false;
	std::atomic<double> ChangedAt{-1.0};  // asset registry events may come from other threads
	FDelegateHandle Added, Removed, Renamed;
};

// An error (sent as NodeError for the slot) or a warning (sent as a Log event).
struct FLuvSlotProblem
{
	uint64 SlotId = 0;
	bool bError = false;
	uint32 Code = 0;  // errors: 1 not found, 2 not a material
	FString Message;
};

class FLuvMaterialSlots : public FGCObject
{
public:
	FLuvMaterialSlots() = default;
	virtual ~FLuvMaterialSlots() override = default;

	// Applies one MaterialSlot record. An empty path means the default
	// material with BaseColor; otherwise the material at Path (loaded when
	// the path differs from the slot's last one) with Params set on it.
	// Every call sets the full list: a parameter left out goes back to the
	// material's default.
	void Apply(uint64 SlotId, const FString& Path, const TArray<FLuvParam>& Params, const FLinearColor& BaseColor);

	// The material meshes of this slot use, or null for an unknown slot.
	UMaterialInterface* Find(uint64 SlotId) const;
	void Clear();

	// What Maya should hear since the last call.
	TArray<FLuvMaterialInfo> TakeInfos();
	TArray<FLuvSlotProblem> TakeProblems();

	// Static switch permutations built for this slot (tests).
	int32 PermutationBuilds(uint64 SlotId) const;

	// Applies again the slots whose texture files changed on disk since they
	// were built. Returns how many slots were applied.
	int32 ReloadChangedFiles();

	// Applies again the slots whose material was missing (or not a material)
	// and now is one. Returns how many slots were applied.
	int32 ReloadMissing();

	// Texture parameters may name an image file instead of a texture asset.
	FLuvFileTextures& FileTextures() { return Files; }

	// M_LuvDefault from the plugin content (the engine's default material if it is missing).
	UMaterialInterface* DefaultMaterial();

	// FGCObject
	virtual void AddReferencedObjects(FReferenceCollector& Collector) override;
	virtual FString GetReferencerName() const override { return TEXT("FLuvMaterialSlots"); }

private:
	struct FSlot
	{
		FString Path;
		bool bLoaded = false;   // Path was applied at least once
		bool bDefault = true;   // Base is the default material
		TObjectPtr<UMaterialInterface> Base = nullptr;
		TMap<FName, luv::protocol::ParamKind> Known;  // Base's parameters
		TArray<TPair<FName, bool>> Switches;            // sorted by name; empty = no switch instance
		TObjectPtr<UMaterialInstanceConstant> SwitchInstance = nullptr;
		TObjectPtr<UMaterialInstanceDynamic> Instance = nullptr;
		TSet<FString> Warned;  // warnings already sent since the last load
		TArray<FLuvParam> LastParams;  // the last Apply's list, for ReloadChangedFiles
		FLinearColor LastBaseColor = FLinearColor::Gray;
		int32 Builds = 0;
	};

	void Load(uint64 SlotId, FSlot& Slot, const FString& Path);
	UTexture* Texture(uint64 SlotId, FSlot& Slot, const FString& Text, FName Name, const FLuvFileTextures::FLook& Look);
	void ApplyDefault(uint64 SlotId, FSlot& Slot, const TArray<FLuvParam>& Params, const FLinearColor& BaseColor);
	void Warn(uint64 SlotId, FSlot& Slot, const FString& Message);

	TMap<uint64, FSlot> Slots;
	TArray<FLuvMaterialInfo> Infos;
	TArray<FLuvSlotProblem> Problems;
	TObjectPtr<UMaterialInterface> LoadedDefault = nullptr;
	FLuvFileTextures Files;
};
