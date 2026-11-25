// LuvSceneReplica - turns Maya's node, transform, mesh, light and engine actor
// records into components (and spawned actors) under one transient ALiveUnrealViewportRoot actor in the editor
// world. Game thread only.
#pragma once

#include <cstddef>

#include "CoreMinimal.h"
#include "LuvCoords.h"
#include "LuvEngineActors.h"
#include "LuvLights.h"
#include "LuvMaterialSlots.h"
#include "UObject/GCObject.h"

class AActor;
class ALiveUnrealViewportRoot;
class UWorld;
class ULightComponent;
class USceneComponent;

class FLuvSceneReplica : public FGCObject
{
public:
	struct FApplyResult
	{
		// Meshes whose frame arrived for a topology this side does not hold.
		TArray<uint64> TopologyWanted;
		// Records that named a node this side does not know.
		int32 UnknownIds = 0;
		// Mesh and material slot records that failed the protocol checks (dropped).
		int32 BadRecords = 0;
		// What Maya should hear about the slots this request changed.
		TArray<FLuvMaterialInfo> MaterialInfos;
		TArray<FLuvSlotProblem> SlotProblems;
		// Warnings for Maya (sent as Log events), for example an extension
		// entry of a light that names no property.
		TArray<FString> Warnings;
		// Engine actor nodes whose asset could not be placed.
		TArray<FLuvNodeError> NodeErrors;
		// Messages for Maya sent as info Log events (the session adds bake results).
		TArray<FString> Infos;
	};

	FLuvSceneReplica() = default;
	virtual ~FLuvSceneReplica() override;

	// Applies every node, transform, mesh and material slot record of one
	// request (the whole request block, header included). A FullSync request
	// first removes every node and slot. Up is Maya's up axis for this request.
	void Apply(UWorld* World, const std::byte* Request, uint32 Bytes, LuvCoords::EMayaUp Up, FApplyResult& Out);

	// Removes every node, every slot and the root actor.
	void Clear();

	int32 NumNodes() const { return Nodes.Num(); }
	USceneComponent* FindComponent(uint64 Id) const;
	// The Maya name the node was last sent with (empty for an unknown id).
	FString FindMayaName(uint64 Id) const;
	// The UE light of a Light node, or null.
	ULightComponent* FindLight(uint64 Id) const;
	// The spawned actor of an EngineActor node, or null.
	AActor* FindActor(uint64 Id) const;
	ALiveUnrealViewportRoot* GetRoot() const { return Root; }
	FLuvMaterialSlots& GetMaterials() { return Materials; }

	// FGCObject
	virtual void AddReferencedObjects(FReferenceCollector& Collector) override;
	virtual FString GetReferencerName() const override { return TEXT("FLuvSceneReplica"); }

private:
	struct FNode
	{
		uint64 ParentId = 0;
		uint32 Kind = 0;
		bool bVisible = true;
		FString MayaName;
		TObjectPtr<USceneComponent> Component = nullptr;
		// Light nodes: the light component under Component, the type it was
		// made for, the extension names it got and the names already warned about.
		TObjectPtr<ULightComponent> Light = nullptr;
		luv::protocol::LightType LightType = luv::protocol::LightType::Point;
		TArray<FName> LightExtensions;
		TSet<FString> WarnedExtensions;
		// EngineActor nodes: the spawned actor and the asset path last asked
		// for (kept when spawning failed, so the error is reported once).
		TObjectPtr<AActor> Actor = nullptr;
		FString ActorPath;
		bool bActorRequested = false;
	};

	bool EnsureRoot(UWorld* World);
	void Upsert(uint64 Id, uint64 ParentId, uint32 Kind, uint32 Flags, const FString& Name);
	void Remove(uint64 Id);
	void DestroyNode(FNode& Node);
	void ApplyLight(uint64 Id, FNode& Node, const FLuvLightValues& Values, LuvCoords::EMayaUp Up, FApplyResult& Out);
	void ApplyEngineActor(uint64 Id, FNode& Node, const FString& Path, const TArray<FLuvParam>& Props, FApplyResult& Out);
	void AttachToParent(uint64 Id, FNode& Node);
	void RefreshVisibility();
	void DestroyNodes();
	void ApplySlot(const luv::protocol::RecordReader& Reader, const luv::protocol::RecordView& Record, FApplyResult& Out);
	// Points every mesh section at the material of its slot.
	void AssignMaterials();

	TObjectPtr<ALiveUnrealViewportRoot> Root = nullptr;
	TMap<uint64, FNode> Nodes;
	// The material of each Maya shading group.
	FLuvMaterialSlots Materials;
};
