#include "LuvMaterialSlots.h"

#include "AssetRegistry/IAssetRegistry.h"

#include "Engine/Texture.h"
#include "HAL/PlatformTime.h"
#include "LuvCoords.h"
#include "LuvLog.h"
#include "MaterialDomain.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/PackageName.h"
#include "StaticParameterSet.h"
#include "UObject/Package.h"

using luv::protocol::MaterialLoad;
using luv::protocol::ParamKind;

namespace
{
// Loads an asset without the engine's own warnings for a missing one. An asset
// made in this editor session and not saved yet exists only in memory, so it is
// looked up there before the package file on disk.
UObject* LoadQuietly(const FString& Path)
{
	const FString PackageName = FPackageName::ObjectPathToPackageName(Path);
	if (!FPackageName::IsValidLongPackageName(PackageName))
	{
		return nullptr;
	}
	if (UObject* InMemory = FindObject<UObject>(nullptr, *Path); IsValid(InMemory))
	{
		return InMemory;
	}
	if (!FPackageName::DoesPackageExist(PackageName))
	{
		return nullptr;
	}
	return StaticLoadObject(UObject::StaticClass(), nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
}

// The texture a material's texture parameter has when nothing sets it.
UTexture* DefaultTexture(UMaterialInterface* Material, FName Name)
{
	UTexture* Default = nullptr;
	Material->GetTextureParameterValue(FHashedMaterialParameterInfo(Name), Default);
	return Default;
}

// The material's own parameters (not those of material layers) with their
// default values, sorted by name.
void GatherParams(UMaterialInterface* Material, TArray<FLuvParam>& Out, TMap<FName, ParamKind>& Known)
{
	TArray<FMaterialParameterInfo> Infos;
	TArray<FGuid> Ids;
	auto Add = [&](const FMaterialParameterInfo& Info, ParamKind Kind) -> FLuvParam*
	{
		if (Info.Association != EMaterialParameterAssociation::GlobalParameter)
		{
			return nullptr;
		}
		Known.Add(Info.Name, Kind);
		FLuvParam& P = Out.AddDefaulted_GetRef();
		P.Name = Info.Name;
		P.Kind = Kind;
		return &P;
	};

	Material->GetAllScalarParameterInfo(Infos, Ids);
	for (const FMaterialParameterInfo& Info : Infos)
	{
		float V = 0.0f;
		if (FLuvParam* P = Add(Info, ParamKind::Scalar); P && Material->GetScalarParameterDefaultValue(Info, V))
		{
			P->Value = FLinearColor(V, 0, 0, 0);
		}
	}
	Material->GetAllVectorParameterInfo(Infos, Ids);
	for (const FMaterialParameterInfo& Info : Infos)
	{
		FLinearColor V;
		if (FLuvParam* P = Add(Info, ParamKind::Vector); P && Material->GetVectorParameterDefaultValue(Info, V))
		{
			P->Value = V;
		}
	}
	Material->GetAllTextureParameterInfo(Infos, Ids);
	for (const FMaterialParameterInfo& Info : Infos)
	{
		UTexture* V = nullptr;
		if (FLuvParam* P = Add(Info, ParamKind::Texture); P && Material->GetTextureParameterDefaultValue(Info, V) && V)
		{
			P->Text = V->GetPathName();
		}
	}
#if WITH_EDITORONLY_DATA
	Material->GetAllStaticSwitchParameterInfo(Infos, Ids);
	for (const FMaterialParameterInfo& Info : Infos)
	{
		bool bV = false;
		FGuid Guid;
		if (FLuvParam* P = Add(Info, ParamKind::Switch); P && Material->GetStaticSwitchParameterDefaultValue(Info, bV, Guid))
		{
			P->Value = FLinearColor(bV ? 1.0f : 0.0f, 0, 0, 0);
		}
	}
#endif
	Out.Sort([](const FLuvParam& A, const FLuvParam& B) { return A.Name.LexicalLess(B.Name); });
}

const TCHAR* KindName(ParamKind Kind)
{
	switch (Kind)
	{
	case ParamKind::Scalar: return TEXT("scalar");
	case ParamKind::Vector: return TEXT("vector");
	case ParamKind::Texture: return TEXT("texture");
	default: return TEXT("switch");
	}
}
}  // namespace

UMaterialInterface* FLuvMaterialSlots::DefaultMaterial()
{
	if (!LoadedDefault)
	{
		LoadedDefault = LoadObject<UMaterialInterface>(nullptr, TEXT("/LiveUnrealViewport/M_LuvDefault.M_LuvDefault"));
		if (!LoadedDefault)
		{
			UE_LOG(LogLiveUnrealViewport, Warning, TEXT("M_LuvDefault is missing from the plugin content; using the engine's default material."));
			LoadedDefault = UMaterial::GetDefaultMaterial(MD_Surface);
		}
	}
	return LoadedDefault;
}

void FLuvMaterialSlots::Load(uint64 SlotId, FSlot& Slot, const FString& Path)
{
	Slot.Path = Path;
	Slot.bLoaded = true;
	Slot.Known.Reset();
	Slot.Switches.Reset();
	Slot.SwitchInstance = nullptr;
	Slot.Instance = nullptr;
	Slot.Warned.Reset();
	Slot.bDefault = true;
	Slot.Base = DefaultMaterial();
	if (Path.IsEmpty())
	{
		return;
	}

	FLuvMaterialInfo& Info = Infos.AddDefaulted_GetRef();
	Info.SlotId = SlotId;
	Info.Path = Path;
	UObject* Loaded = LoadQuietly(Path);
	UMaterialInterface* Material = Cast<UMaterialInterface>(Loaded);
	if (!Material)
	{
		Info.Result = Loaded ? MaterialLoad::NotAMaterial : MaterialLoad::NotFound;
		FLuvSlotProblem& P = Problems.AddDefaulted_GetRef();
		P.SlotId = SlotId;
		P.bError = true;
		P.Code = Loaded ? 2u : 1u;
		P.Message = Loaded ? FString::Printf(TEXT("'%s' is not a material; the default material is shown (choose a material in the Material Window)."), *Path)
						   : FString::Printf(TEXT("UE material '%s' was not found; the default material is shown (check the path in the Material Window)."), *Path);
		UE_LOG(LogLiveUnrealViewport, Warning, TEXT("Slot %llu: %s"), (unsigned long long)SlotId, *P.Message);
		return;
	}
	Slot.bDefault = false;
	Slot.Base = Material;
	GatherParams(Material, Info.Params, Slot.Known);
}

void FLuvMaterialSlots::Warn(uint64 SlotId, FSlot& Slot, const FString& Message)
{
	if (Slot.Warned.Contains(Message))
	{
		return;
	}
	Slot.Warned.Add(Message);
	FLuvSlotProblem& P = Problems.AddDefaulted_GetRef();
	P.SlotId = SlotId;
	P.Message = Message;
	UE_LOG(LogLiveUnrealViewport, Warning, TEXT("Slot %llu: %s"), (unsigned long long)SlotId, *Message);
}

void FLuvMaterialSlots::Apply(uint64 SlotId, const FString& Path, const TArray<FLuvParam>& Params, const FLinearColor& BaseColor)
{
	FSlot& Slot = Slots.FindOrAdd(SlotId);
	if (&Params != &Slot.LastParams)
	{
		Slot.LastParams = Params;
	}
	Slot.LastBaseColor = BaseColor;
	if (!Slot.bLoaded || Slot.Path != Path)
	{
		Load(SlotId, Slot, Path);
	}

	// Sort the list into what the material has; anything else is a warning.
	TArray<const FLuvParam*> Values;
	TArray<TPair<FName, bool>> Switches;
	if (!Slot.bDefault)
	{
		for (const FLuvParam& P : Params)
		{
			const ParamKind* Kind = Slot.Known.Find(P.Name);
			if (!Kind || *Kind != P.Kind)
			{
				Warn(SlotId, Slot, Kind ? FString::Printf(TEXT("parameter '%s' of '%s' is a %s, not a %s; ignored."), *P.Name.ToString(),
											  *Slot.Path, KindName(*Kind), KindName(P.Kind))
										: FString::Printf(TEXT("'%s' has no parameter '%s'; ignored."), *Slot.Path, *P.Name.ToString()));
				continue;
			}
			if (P.Kind == ParamKind::Switch)
			{
				Switches.Emplace(P.Name, P.Value.R != 0.0f);
			}
			else
			{
				Values.Add(&P);
			}
		}
		Switches.Sort([](const TPair<FName, bool>& A, const TPair<FName, bool>& B) { return A.Key.LexicalLess(B.Key); });
	}

	// Static switches need a constant instance with its own shader
	// permutation; it is rebuilt only when a switch value changes.
	if (Switches != Slot.Switches)
	{
		Slot.Switches = Switches;
		Slot.SwitchInstance = nullptr;
		if (Switches.Num() > 0)
		{
			UMaterialInstanceConstant* Constant = NewObject<UMaterialInstanceConstant>(GetTransientPackage(), NAME_None, RF_Transient);
			Constant->SetParentEditorOnly(Slot.Base);
			FStaticParameterSet Set;
			for (const TPair<FName, bool>& S : Switches)
			{
				Set.StaticSwitchParameters.Add(FStaticSwitchParameter(FMaterialParameterInfo(S.Key), S.Value, true, FGuid()));
			}
			Constant->UpdateStaticPermutation(Set);
			Slot.SwitchInstance = Constant;
			++Slot.Builds;
		}
	}

	UMaterialInterface* Parent = Slot.SwitchInstance ? static_cast<UMaterialInterface*>(Slot.SwitchInstance) : Slot.Base.Get();
	if (!Slot.Instance || Slot.Instance->Parent != Parent)
	{
		Slot.Instance = UMaterialInstanceDynamic::Create(Parent, GetTransientPackage());
	}
	UMaterialInstanceDynamic* Instance = Slot.Instance;
	Instance->ClearParameterValues();
	if (Slot.bDefault)
	{
		ApplyDefault(SlotId, Slot, Params, BaseColor);
		return;
	}
	for (const FLuvParam* P : Values)
	{
		switch (P->Kind)
		{
		case ParamKind::Scalar:
			Instance->SetScalarParameterValue(P->Name, P->Value.R);
			break;
		case ParamKind::Vector:
			Instance->SetVectorParameterValue(P->Name, P->Value);
			break;
		case ParamKind::Texture:
			if (UTexture* Found = Texture(SlotId, Slot, P->Text, P->Name, FLuvFileTextures::FLook::Like(DefaultTexture(Parent, P->Name))))
			{
				Instance->SetTextureParameterValue(P->Name, Found);
			}
			break;
		default:
			break;
		}
	}
}

int32 FLuvMaterialSlots::ReloadChangedFiles()
{
	const TSet<FString> Changed = Files.Changed();
	if (Changed.Num() == 0)
	{
		return 0;
	}
	TArray<uint64> Again;
	for (const TPair<uint64, FSlot>& Pair : Slots)
	{
		for (const FLuvParam& P : Pair.Value.LastParams)
		{
			if (P.Kind == ParamKind::Texture && FLuvFileTextures::IsFilePath(P.Text) &&
				Changed.Contains(FLuvFileTextures::KeyOf(P.Text)))
			{
				Again.Add(Pair.Key);
				break;
			}
		}
	}
	for (uint64 SlotId : Again)
	{
		FSlot& Slot = Slots[SlotId];
		const TArray<FLuvParam> Params = Slot.LastParams;
		Apply(SlotId, Slot.Path, Params, Slot.LastBaseColor);
	}
	return Again.Num();
}

int32 FLuvMaterialSlots::ReloadMissing()
{
	TArray<uint64> Again;
	for (const TPair<uint64, FSlot>& Pair : Slots)
	{
		const FSlot& Slot = Pair.Value;
		if (Slot.bLoaded && Slot.bDefault && !Slot.Path.IsEmpty() && Cast<UMaterialInterface>(LoadQuietly(Slot.Path)))
		{
			Again.Add(Pair.Key);
		}
	}
	for (uint64 SlotId : Again)
	{
		FSlot& Slot = Slots[SlotId];
		Slot.bLoaded = false;
		const TArray<FLuvParam> Params = Slot.LastParams;
		Apply(SlotId, Slot.Path, Params, Slot.LastBaseColor);
	}
	return Again.Num();
}

UMaterialInterface* FLuvMaterialSlots::Find(uint64 SlotId) const
{
	const FSlot* Slot = Slots.Find(SlotId);
	return Slot ? Slot->Instance.Get() : nullptr;
}

void FLuvMaterialSlots::Clear()
{
	Slots.Empty();
	Files.Clear();
	Infos.Empty();
	Problems.Empty();
}

TArray<FLuvMaterialInfo> FLuvMaterialSlots::TakeInfos()
{
	return MoveTemp(Infos);
}

TArray<FLuvSlotProblem> FLuvMaterialSlots::TakeProblems()
{
	return MoveTemp(Problems);
}

int32 FLuvMaterialSlots::PermutationBuilds(uint64 SlotId) const
{
	const FSlot* Slot = Slots.Find(SlotId);
	return Slot ? Slot->Builds : 0;
}

UTexture* FLuvMaterialSlots::Texture(uint64 SlotId, FSlot& Slot, const FString& Text, FName Name, const FLuvFileTextures::FLook& Look)
{
	if (FLuvFileTextures::IsFilePath(Text))
	{
		FString Error;
		UTexture* Found = Files.Get(Text, Look, Error);
		if (!Found)
		{
			Warn(SlotId, Slot, FString::Printf(TEXT("parameter '%s': %s; ignored."), *Name.ToString(), *Error));
		}
		return Found;
	}
	UTexture* Found = Cast<UTexture>(LoadQuietly(Text));
	if (!Found)
	{
		Warn(SlotId, Slot, FString::Printf(TEXT("texture '%s' for parameter '%s' not found; ignored."), *Text, *Name.ToString()));
	}
	return Found;
}

void FLuvMaterialSlots::ApplyDefault(uint64 SlotId, FSlot& Slot, const TArray<FLuvParam>& Params, const FLinearColor& BaseColor)
{
	UMaterialInstanceDynamic* Instance = Slot.Instance;
	Instance->SetVectorParameterValue(TEXT("BaseColor"), BaseColor);
	const FLuvParam* File = nullptr;
	const FLuvParam* Srgb = nullptr;
	const FLuvParam* UV = nullptr;
	for (const FLuvParam& P : Params)
	{
		if (P.Name == TEXT("BaseColorTexture") && P.Kind == ParamKind::Texture) File = &P;
		if (P.Name == TEXT("BaseColorTextureSrgb") && P.Kind == ParamKind::Scalar) Srgb = &P;
		if (P.Name == TEXT("BaseColorUV") && P.Kind == ParamKind::Vector) UV = &P;
	}
	if (!File)
	{
		return;
	}
	FLuvFileTextures::FLook Look;
	Look.bSRGB = !Srgb || Srgb->Value.R != 0.0f;
	if (UTexture* Found = Texture(SlotId, Slot, File->Text, File->Name, Look))
	{
		Instance->SetTextureParameterValue(TEXT("BaseColorTexture"), Found);
		const FLinearColor Repeat = UV ? UV->Value : FLinearColor(1.0f, 1.0f, 0.0f, 0.0f);
		Instance->SetVectorParameterValue(TEXT("BaseColorUV"), LuvCoords::TextureTransform(Repeat.R, Repeat.G, Repeat.B, Repeat.A));
	}
}

void FLuvMaterialSlots::AddReferencedObjects(FReferenceCollector& Collector)
{
	for (TPair<uint64, FSlot>& Pair : Slots)
	{
		Collector.AddReferencedObject(Pair.Value.Base);
		Collector.AddReferencedObject(Pair.Value.SwitchInstance);
		Collector.AddReferencedObject(Pair.Value.Instance);
	}
	Collector.AddReferencedObject(LoadedDefault);
	Files.AddReferencedObjects(Collector);
}

TArray<FString> LuvListMaterials(const FString& Folder)
{
	FString PackagePath = Folder;
	PackagePath.RemoveFromEnd(TEXT("/"));
	FARFilter Filter;
	Filter.PackagePaths.Add(FName(PackagePath.IsEmpty() ? TEXT("/Game") : *PackagePath));
	Filter.bRecursivePaths = true;
	Filter.ClassPaths.Add(UMaterial::StaticClass()->GetClassPathName());
	Filter.ClassPaths.Add(UMaterialInstanceConstant::StaticClass()->GetClassPathName());
	Filter.bRecursiveClasses = true;
	TArray<FAssetData> Assets;
	IAssetRegistry::GetChecked().GetAssets(Filter, Assets);
	TArray<FString> Paths;
	for (const FAssetData& Asset : Assets)
	{
		Paths.Add(Asset.GetObjectPathString());
	}
	Paths.Sort();
	return Paths;
}

void FLuvMaterialListWatch::Start()
{
	if (Added.IsValid())
	{
		return;
	}
	IAssetRegistry& Registry = IAssetRegistry::GetChecked();
	Added = Registry.OnAssetAdded().AddRaw(this, &FLuvMaterialListWatch::OnAsset);
	Removed = Registry.OnAssetRemoved().AddRaw(this, &FLuvMaterialListWatch::OnAsset);
	Renamed = Registry.OnAssetRenamed().AddLambda([this](const FAssetData& Asset, const FString&) { OnAsset(Asset); });
}

void FLuvMaterialListWatch::Stop()
{
	if (Added.IsValid())
	{
		if (IAssetRegistry* Registry = IAssetRegistry::Get())
		{
			Registry->OnAssetAdded().Remove(Added);
			Registry->OnAssetRemoved().Remove(Removed);
			Registry->OnAssetRenamed().Remove(Renamed);
		}
		Added.Reset();
		Removed.Reset();
		Renamed.Reset();
	}
	Folder.Reset();
	Paths.Reset();
	bAnswered = false;
	ChangedAt = -1.0;
}

void FLuvMaterialListWatch::Answered(const FString& InFolder, const FString& InPaths)
{
	Folder = InFolder;
	Paths = InPaths;
	bAnswered = true;
}

void FLuvMaterialListWatch::Changed(double Now)
{
	ChangedAt = Now;
}

bool FLuvMaterialListWatch::Due(double Now, FString& OutFolder)
{
	double At = ChangedAt.load();
	if (!bAnswered || At < 0.0 || Now - At < kQuietSeconds)
	{
		return false;
	}
	ChangedAt.compare_exchange_strong(At, -1.0);  // a change since keeps its own wait
	OutFolder = Folder;
	return true;
}

bool FLuvMaterialListWatch::IsMaterialClass(const FTopLevelAssetPath& Class)
{
	return Class == UMaterial::StaticClass()->GetClassPathName() ||
		   Class == UMaterialInstanceConstant::StaticClass()->GetClassPathName();
}

void FLuvMaterialListWatch::OnAsset(const FAssetData& Asset)
{
	if (IsMaterialClass(Asset.AssetClassPath))
	{
		Changed(FPlatformTime::Seconds());
	}
}
