// LuvSceneReplica - turns Maya's node, transform, mesh, light, engine actor
// and GPU cache records into components (and spawned actors) under one
// transient ALiveUnrealViewportRoot actor in the editor world. A GPU cache
// node becomes a streamed mesh whose frames this side reads from the cache's
// Alembic file at the request's Maya time. Game thread only.
#pragma once

#include <cstddef>

#include "CoreMinimal.h"
#include "LuvAbcCache.h"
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
		// The client's scene was gone from the world (another level opened,
		// or the root actor deleted): the client should send all of it again.
		bool bFullSyncWanted = false;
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

	// Opens again the GPU cache files changed on disk since they were read;
	// their nodes show the new file from the next request on.
	void ReloadChangedCacheFiles();

	// Slots whose UE material was missing take it once it exists (made,
	// renamed or moved in UE since), and their meshes show it.
	void ReloadMissingMaterials();

	int32 NumNodes() const { return Nodes.Num(); }
	USceneComponent* FindComponent(uint64 Id) const;
	// The Maya name the node was last sent with (empty for an unknown id).
	FString FindMayaName(uint64 Id) const;
	// The UE light of a Light node, or null.
	ULightComponent* FindLight(uint64 Id) const;
	// The spawned actor of an EngineActor node, or null.
	AActor* FindActor(uint64 Id) const;
	// LevelActor nodes that have their LevelActor record: the actor they
	// stand for and where Maya has them (UE world transform).
	struct FLevelActorNode
	{
		uint64 Id = 0;
		FString Guid;
		FString Path;
		uint32 Flags = 0;  // LevelActorFlags
		FTransform World;
	};
	TArray<FLevelActorNode> LevelActorNodes() const;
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
		uint32 Flags = 0;  // NodeUpsert flags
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
		// GpuCache nodes: the Alembic file and the file frame and axes the
		// mesh shows (INDEX_NONE = read again).
		FString CacheFile;
		int32 CacheFrame = INDEX_NONE;
		LuvCoords::EMayaUp CacheUp = LuvCoords::EMayaUp::Y;
		// LevelActor nodes: the level actor's GUID and path, and the flags
		// (an actor of the level, never owned or destroyed by the replica).
		FString LevelGuid;
		FString LevelPath;
		uint32 LevelFlags = 0;
	};
	// An Alembic file used by GPU cache nodes (several nodes often share one),
	// with the last frame read from it.
	struct FCacheFile
	{
		TUniquePtr<FLuvAbcCache> Cache;
		FDateTime Stamp;
		FString Error;
		int32 ReadFrame = INDEX_NONE;
		bool bReadOk = false;
		FLuvAbcFrame Frame;
	};

	bool EnsureRoot(UWorld* World);
	void Upsert(uint64 Id, uint64 ParentId, uint32 Kind, uint32 Flags, const FString& Name);
	// The node's flags on its components: collision, lighting channels.
	void ApplyFlags(FNode& Node);
	void Remove(uint64 Id);
	void DestroyNode(FNode& Node);
	void ApplyLight(uint64 Id, FNode& Node, const FLuvLightValues& Values, LuvCoords::EMayaUp Up, FApplyResult& Out);
	void ApplyEngineActor(uint64 Id, FNode& Node, const FString& Path, const TArray<FLuvParam>& Props, FApplyResult& Out);
	void ApplyGpuCache(uint64 Id, FNode& Node, const FString& File, const FString& GeometryPath, FApplyResult& Out);
	FCacheFile& OpenCacheFile(const FString& File);
	// Shows each GPU cache's frame for MayaSeconds; true when a mesh got a new topology.
	bool UpdateGpuCaches(LuvCoords::EMayaUp Up);
	void AttachToParent(uint64 Id, FNode& Node);
	void RefreshVisibility();
	void DestroyNodes();
	void ApplySlot(const luv::protocol::RecordReader& Reader, const luv::protocol::RecordView& Record, FApplyResult& Out);
	// Points every mesh section at the material of its slot.
	void AssignMaterials();

	TObjectPtr<ALiveUnrealViewportRoot> Root = nullptr;
	// The client's nodes were dropped with their world or root; cleared by
	// the client's next full update.
	bool bSceneLost = false;
	TMap<uint64, FNode> Nodes;
	// The material of each Maya shading group.
	FLuvMaterialSlots Materials;
	// GPU cache files by path, and Maya's time of the last Time record.
	TMap<FString, FCacheFile> CacheFiles;
	double MayaSeconds = 0.0;
};
