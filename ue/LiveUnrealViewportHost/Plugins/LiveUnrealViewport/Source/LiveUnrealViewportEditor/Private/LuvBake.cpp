#include "LuvBake.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "LuvMeshComponent.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MeshDescription.h"
#include "Misc/PackageName.h"
#include "StaticMeshAttributes.h"
#include "StaticParameterSet.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace
{
const TCHAR* kFolder = TEXT("/Game/LiveUnrealViewport/Baked/");

// A package name under kFolder that no loaded object or file uses yet.
FString UniquePackageName(const FString& Base)
{
	FString Clean = FPaths::MakeValidFileName(Base, TEXT('_')).Replace(TEXT(" "), TEXT("_"));
	if (Clean.IsEmpty())
	{
		Clean = TEXT("Baked");
	}
	for (int32 N = 0;; ++N)
	{
		const FString Name = kFolder + (N == 0 ? Clean : FString::Printf(TEXT("%s_%d"), *Clean, N));
		if (!FindPackage(nullptr, *Name) && !FPackageName::DoesPackageExist(Name))
		{
			return Name;
		}
	}
}

// What a baked slot can refer to: not a transient dynamic instance.
UMaterialInterface* SavableMaterial(UMaterialInterface* Material)
{
	while (UMaterialInstanceDynamic* Dynamic = Cast<UMaterialInstanceDynamic>(Material))
	{
		Material = Dynamic->Parent;
	}
	while (Material && Material->HasAnyFlags(RF_Transient))
	{
		UMaterialInstance* Instance = Cast<UMaterialInstance>(Material);
		Material = Instance ? Instance->Parent.Get() : nullptr;
	}
	return Material;
}

bool SavePackageOf(UObject* Asset)
{
	UPackage* Package = Asset->GetPackage();
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	const FString File = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
	return UPackage::SavePackage(Package, Asset, *File, Args);
}

// The material a baked slot keeps. A slot shows a transient dynamic instance
// carrying Maya's parameter values, possibly over a transient instance that
// holds static switches; both would be lost on save. When either carries
// anything, a material instance constant with the same parent, values and
// switches is made next to the mesh (BaseName), otherwise the slot refers
// to the saved material itself.
UMaterialInterface* BakeSlotMaterial(UMaterialInterface* Material, const FString& BaseName, bool bSave,
	TArray<UMaterialInstanceConstant*>& OutMade, FString& OutError)
{
	UMaterialInstanceDynamic* Dynamic = Cast<UMaterialInstanceDynamic>(Material);
	if (!Dynamic)
	{
		return SavableMaterial(Material);
	}
	UMaterialInterface* Parent = Dynamic->Parent;
	FStaticParameterSet Statics;
	UMaterialInstance* Switches = Cast<UMaterialInstance>(Parent);
	if (Switches && Switches->HasAnyFlags(RF_Transient))
	{
		Switches->GetStaticParameterValues(Statics);
		Parent = Switches->Parent;
	}
	Parent = SavableMaterial(Parent);
	const bool bHasValues = Dynamic->ScalarParameterValues.Num() + Dynamic->VectorParameterValues.Num() +
		Dynamic->TextureParameterValues.Num() > 0;
	if (!Parent || (!bHasValues && Statics.IsEmpty()))
	{
		return Parent;
	}

	const FString PackageName = UniquePackageName(BaseName);
	UPackage* Package = CreatePackage(*PackageName);
	UMaterialInstanceConstant* Constant = NewObject<UMaterialInstanceConstant>(
		Package, FName(*FPackageName::GetLongPackageAssetName(PackageName)), RF_Public | RF_Standalone);
	Constant->SetParentEditorOnly(Parent);
	for (const FScalarParameterValue& V : Dynamic->ScalarParameterValues)
	{
		Constant->SetScalarParameterValueEditorOnly(V.ParameterInfo, V.ParameterValue);
	}
	for (const FVectorParameterValue& V : Dynamic->VectorParameterValues)
	{
		Constant->SetVectorParameterValueEditorOnly(V.ParameterInfo, V.ParameterValue);
	}
	for (const FTextureParameterValue& V : Dynamic->TextureParameterValues)
	{
		if (V.ParameterValue && !V.ParameterValue->HasAnyFlags(RF_Transient))
		{
			Constant->SetTextureParameterValueEditorOnly(V.ParameterInfo, V.ParameterValue);
		}
	}
	if (!Statics.IsEmpty())
	{
		Constant->UpdateStaticPermutation(Statics);
	}
	Constant->PostEditChange();
	Constant->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Constant);
	OutMade.Add(Constant);
	if (bSave && !SavePackageOf(Constant) && OutError.IsEmpty())
	{
		OutError = PackageName;
	}
	return Constant;
}

void BuildDescription(const ULuvMeshComponent& Mesh, FMeshDescription& Out)
{
	FStaticMeshAttributes Attributes(Out);
	Attributes.Register();
	const FLuvMeshTopologyData& Topology = Mesh.GetTopology();
	const FLuvMeshFrameData& Frame = *Mesh.GetFrame();
	TVertexAttributesRef<FVector3f> Positions = Attributes.GetVertexPositions();
	TVertexInstanceAttributesRef<FVector3f> Normals = Attributes.GetVertexInstanceNormals();
	TVertexInstanceAttributesRef<FVector3f> Tangents = Attributes.GetVertexInstanceTangents();
	TVertexInstanceAttributesRef<float> Signs = Attributes.GetVertexInstanceBinormalSigns();
	TVertexInstanceAttributesRef<FVector2f> UVs = Attributes.GetVertexInstanceUVs();
	TPolygonGroupAttributesRef<FName> SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();

	const int32 NumVertices = int32(Topology.NumVertices);
	Out.ReserveNewVertices(NumVertices);
	Out.ReserveNewVertexInstances(NumVertices);
	TArray<FVertexInstanceID> Instances;
	Instances.Reserve(NumVertices);
	for (int32 V = 0; V < NumVertices; ++V)
	{
		const FVertexID Vertex = Out.CreateVertex();
		Positions[Vertex] = Frame.Positions[V];
		const FVertexInstanceID Instance = Out.CreateVertexInstance(Vertex);
		const FVector3f N = Frame.TangentZ.IsValidIndex(V) ? Frame.TangentZ[V] : FVector3f::UpVector;
		const FVector3f T = Frame.TangentX.IsValidIndex(V) ? Frame.TangentX[V] : FVector3f::ForwardVector;
		const FVector3f B = Frame.TangentY.IsValidIndex(V) ? Frame.TangentY[V] : FVector3f::CrossProduct(N, T);
		Normals[Instance] = N;
		Tangents[Instance] = T;
		Signs[Instance] = FVector3f::DotProduct(FVector3f::CrossProduct(N, T), B) < 0.0f ? -1.0f : 1.0f;
		UVs.Set(Instance, 0, Topology.UV0.IsValidIndex(V) ? Topology.UV0[V] : FVector2f::ZeroVector);
		Instances.Add(Instance);
	}

	const TArray<uint32>& Indices = Topology.Indices;
	for (int32 S = 0; S < Topology.Sections.Num(); ++S)
	{
		const FLuvMeshSection& Section = Topology.Sections[S];
		const FPolygonGroupID Group = Out.CreatePolygonGroup();
		SlotNames[Group] = FName(*FString::Printf(TEXT("Slot%d"), S));
		const uint32 End = FMath::Min<uint32>(Section.FirstIndex + Section.NumIndices, uint32(Indices.Num()));
		for (uint32 I = Section.FirstIndex; I + 3 <= End; I += 3)
		{
			const FVertexInstanceID Triangle[3] = {Instances[Indices[I]], Instances[Indices[I + 1]], Instances[Indices[I + 2]]};
			Out.CreateTriangle(Group, Triangle);
		}
	}
}
}  // namespace

namespace LuvBake
{
FLuvBakeResult Bake(ULuvMeshComponent* Mesh, const FString& NodeName, bool bSave)
{
	FLuvBakeResult Result;
	if (!Mesh || !Mesh->GetFrame() || Mesh->GetTopology().Indices.Num() < 3 || !Mesh->GetWorld())
	{
		Result.Error = FString::Printf(TEXT("bake '%s': UE has not received this mesh yet; wait until it shows in the Live view, then bake again"), *NodeName);
		return Result;
	}

	FMeshDescription Description;
	BuildDescription(*Mesh, Description);

	const FString PackageName = UniquePackageName(NodeName);
	UPackage* Package = CreatePackage(*PackageName);
	const FName AssetName(*FPackageName::GetLongPackageAssetName(PackageName));
	UStaticMesh* StaticMesh = NewObject<UStaticMesh>(Package, AssetName, RF_Public | RF_Standalone);
	FString UnsavedMaterial;
	for (int32 S = 0; S < Mesh->GetNumSections(); ++S)
	{
		const FName Slot(*FString::Printf(TEXT("Slot%d"), S));
		UMaterialInterface* Material = BakeSlotMaterial(Mesh->GetMaterial(S),
			FString::Printf(TEXT("%s_Slot%d"), *AssetName.ToString(), S), bSave, Result.Materials, UnsavedMaterial);
		StaticMesh->GetStaticMaterials().Add(FStaticMaterial(Material, Slot, Slot));
	}
	UStaticMesh::FBuildMeshDescriptionsParams Params;
	Params.bBuildSimpleCollision = false;
	Params.bFastBuild = false;
	Params.bCommitMeshDescription = true;
	StaticMesh->BuildFromMeshDescriptions({&Description}, Params);
	StaticMesh->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(StaticMesh);

	if (bSave && !SavePackageOf(StaticMesh))
	{
		Result.Error = FString::Printf(TEXT("bake '%s': %s was made but could not be saved; check that the project's Content folder can be written, then bake again"), *NodeName, *PackageName);
	}
	else if (!UnsavedMaterial.IsEmpty())
	{
		Result.Error = FString::Printf(TEXT("bake '%s': material %s was made but could not be saved; check that the project's Content folder can be written, then bake again"), *NodeName, *UnsavedMaterial);
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AStaticMeshActor* Actor = Mesh->GetWorld()->SpawnActor<AStaticMeshActor>(
		AStaticMeshActor::StaticClass(), Mesh->GetComponentTransform(), SpawnParams);
	if (Actor)
	{
		Actor->GetStaticMeshComponent()->SetStaticMesh(StaticMesh);
#if WITH_EDITOR
		Actor->SetActorLabel(AssetName.ToString());
#endif
	}
	Result.Mesh = StaticMesh;
	Result.Actor = Actor;
	return Result;
}
}  // namespace LuvBake
