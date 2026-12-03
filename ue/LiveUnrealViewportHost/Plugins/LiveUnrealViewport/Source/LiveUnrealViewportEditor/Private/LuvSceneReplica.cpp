#include "LuvSceneReplica.h"

#include "Components/LightComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "LiveUnrealViewportRoot.h"
#include "LuvLog.h"
#include "LuvMeshComponent.h"
#include "LuvProperties.h"
#include "LuvMeshData.h"
#include "LuvProtocolInclude.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/Package.h"

using namespace luv::protocol;

namespace
{
// Spawning the root actor and adding components to it can mark the level
// package dirty. The replicated scene is transient, so the level's dirty
// state is put back as it was.
class FKeepLevelClean
{
public:
	explicit FKeepLevelClean(UWorld* World)
	{
		if (World && World->PersistentLevel)
		{
			Package = World->PersistentLevel->GetOutermost();
			bWasDirty = Package->IsDirty();
		}
	}
	~FKeepLevelClean()
	{
		if (Package && !bWasDirty && Package->IsDirty())
		{
			Package->SetDirtyFlag(false);
		}
	}

private:
	UPackage* Package = nullptr;
	bool bWasDirty = true;
};

FName ComponentName(UObject* Outer, UClass* Class, const FString& MayaName)
{
	FString Clean = MayaName.IsEmpty() ? FString(TEXT("Node")) : MayaName;
	for (TCHAR& Ch : Clean)
	{
		if (!FChar::IsAlnum(Ch) && Ch != TEXT('_'))
		{
			Ch = TEXT('_');
		}
	}
	return MakeUniqueObjectName(Outer, Class, FName(*Clean));
}
}  // namespace

FLuvSceneReplica::~FLuvSceneReplica() = default;

USceneComponent* FLuvSceneReplica::FindComponent(uint64 Id) const
{
	const FNode* Node = Nodes.Find(Id);
	return Node ? Node->Component.Get() : nullptr;
}

FString FLuvSceneReplica::FindMayaName(uint64 Id) const
{
	const FNode* Node = Nodes.Find(Id);
	return Node ? Node->MayaName : FString();
}

ULightComponent* FLuvSceneReplica::FindLight(uint64 Id) const
{
	const FNode* Node = Nodes.Find(Id);
	return Node ? Node->Light.Get() : nullptr;
}

AActor* FLuvSceneReplica::FindActor(uint64 Id) const
{
	const FNode* Node = Nodes.Find(Id);
	return Node && IsValid(Node->Actor) ? Node->Actor.Get() : nullptr;
}

void FLuvSceneReplica::AddReferencedObjects(FReferenceCollector& Collector)
{
	Collector.AddReferencedObject(Root);
	for (TPair<uint64, FNode>& Pair : Nodes)
	{
		Collector.AddReferencedObject(Pair.Value.Component);
		Collector.AddReferencedObject(Pair.Value.Light);
		Collector.AddReferencedObject(Pair.Value.Actor);
	}
}

void FLuvSceneReplica::ApplyEngineActor(uint64 Id, FNode& Node, const FString& Path, const TArray<FLuvParam>& Props, FApplyResult& Out)
{
	if (!Node.bActorRequested || Node.ActorPath != Path || (Node.Actor && !IsValid(Node.Actor)))
	{
		LuvEngineActors::Destroy(Node.Actor);
		Node.Actor = nullptr;
		Node.WarnedExtensions.Reset();
		const bool bRepeat = Node.bActorRequested && Node.ActorPath == Path;
		Node.bActorRequested = true;
		Node.ActorPath = Path;
		uint32 Code = 0;
		FString Message;
		const FString Label = Node.Component->GetName();
		Node.Actor = LuvEngineActors::Spawn(Root->GetWorld(), Path, Label, Code, Message);
		if (!Node.Actor)
		{
			if (!bRepeat)
			{
				UE_LOG(LogLiveUnrealViewport, Warning, TEXT("%s"), *Message);
				Out.NodeErrors.Add({Id, Code, Message});
			}
			return;
		}
		Node.Actor->AttachToComponent(Node.Component, FAttachmentTransformRules::SnapToTargetIncludingScale);
		LuvEngineActors::SetHidden(Node.Actor, !Node.Component->IsVisible());
	}
	if (!Node.Actor)
	{
		return;
	}
	TArray<FString> Unknown;
	LuvEngineActors::ApplyProps(Node.Actor, Props, Unknown);
	for (const FString& Name : Unknown)
	{
		bool bAlready = false;
		Node.WarnedExtensions.Add(Name, &bAlready);
		if (!bAlready)
		{
			const FString Message = FString::Printf(TEXT("engine actor '%s': no property '%s' on the actor or its root component takes this value"),
				*Node.Component->GetName(), *Name);
			UE_LOG(LogLiveUnrealViewport, Warning, TEXT("%s"), *Message);
			Out.Warnings.Add(Message);
		}
	}
}

void FLuvSceneReplica::ApplyLight(uint64 Id, FNode& Node, const FLuvLightValues& Values, LuvCoords::EMayaUp Up, FApplyResult& Out)
{
	TArray<FName> ExtensionNames;
	for (const FLuvParam& P : Values.Extensions)
	{
		ExtensionNames.Add(P.Name);
	}
	// A new type needs another component class; a changed extension list
	// starts from a fresh component, so a removed entry's property goes
	// back to its default.
	if (Node.Light && (Node.LightType != Values.Type || Node.LightExtensions != ExtensionNames))
	{
		Root->RemoveInstanceComponent(Node.Light);
		Node.Light->DestroyComponent();
		Node.Light = nullptr;
	}
	if (!Node.Light)
	{
		UClass* Class = LuvLights::ComponentClass(Values.Type);
		ULightComponent* Light = NewObject<ULightComponent>(Root, Class,
			MakeUniqueObjectName(Root, Class, FName(*(Node.Component->GetName() + TEXT("_Light")))), RF_Transient);
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetupAttachment(Node.Component);
		Light->SetRelativeRotation(LuvLights::RelativeRotation(Up));
		// Sizes come in world units; the Maya transform's scale must not scale them again.
		Light->SetUsingAbsoluteScale(true);
		Light->SetWorldScale3D(FVector::OneVector);
		Light->RegisterComponent();
		Root->AddInstanceComponent(Light);
		Node.Light = Light;
		Node.LightType = Values.Type;
		Node.LightExtensions = ExtensionNames;
	}
	else
	{
		Node.Light->SetRelativeRotation(LuvLights::RelativeRotation(Up));
	}
	TArray<FString> Unknown;
	LuvLights::Apply(Node.Light, Values, Unknown);
	if (Node.Flags & kNodeLightingChannels)
	{
		ApplyFlags(Node);  // over a luvUeLightingChannels extension
	}
	for (const FString& Name : Unknown)
	{
		bool bAlready = false;
		Node.WarnedExtensions.Add(Name, &bAlready);
		if (!bAlready)
		{
			const FString Message = FString::Printf(TEXT("light '%s': no light property '%s' takes this value"),
				*Node.Component->GetName(), *Name);
			UE_LOG(LogLiveUnrealViewport, Warning, TEXT("%s"), *Message);
			Out.Warnings.Add(Message);
		}
	}
}

void FLuvSceneReplica::ApplySlot(const RecordReader& Reader, const RecordView& Record, FApplyResult& Out)
{
	const MaterialSlotRecord* S = Record.as<MaterialSlotRecord>();
	if (!validMaterialSlot(Reader, Record))
	{
		++Out.BadRecords;
		return;
	}
	std::string_view PathUtf8;
	Reader.string(S->materialPath, PathUtf8);
	const FUTF8ToTCHAR Path(PathUtf8.data(), int32(PathUtf8.size()));
	TArray<FLuvParam> Params;
	readParams(Reader, Record, S->params, [&Params](const Param& In)
	{
		FLuvParam& P = Params.AddDefaulted_GetRef();
		const FUTF8ToTCHAR Name(In.name.data(), int32(In.name.size()));
		const FUTF8ToTCHAR Text(In.text.data(), int32(In.text.size()));
		P.Name = FName(FString(Name.Length(), Name.Get()));
		P.Kind = In.kind;
		P.Value = FLinearColor(In.value[0], In.value[1], In.value[2], In.value[3]);
		P.Text = FString(Text.Length(), Text.Get());
	});
	Materials.Apply(S->slotId, FString(Path.Length(), Path.Get()), Params,
		FLinearColor(S->baseColor[0], S->baseColor[1], S->baseColor[2], S->baseColor[3]));
}

void FLuvSceneReplica::AssignMaterials()
{
	for (TPair<uint64, FNode>& Pair : Nodes)
	{
		ULuvMeshComponent* Mesh = Cast<ULuvMeshComponent>(Pair.Value.Component);
		if (!Mesh)
		{
			continue;
		}
		const int32 NumSections = Mesh->GetNumSections();
		if (Mesh->GetNumOverrideMaterials() > NumSections)
		{
			Mesh->EmptyOverrideMaterials();
		}
		for (int32 Index = 0; Index < NumSections; ++Index)
		{
			UMaterialInterface* Slot = Materials.Find(Mesh->GetSectionSlot(Index));
			UMaterialInterface* Wanted = Slot ? Slot : Materials.DefaultMaterial();
			if (Mesh->GetMaterial(Index) != Wanted)
			{
				Mesh->SetMaterial(Index, Wanted);
			}
		}
	}
}

bool FLuvSceneReplica::EnsureRoot(UWorld* World)
{
	if (!World)
	{
		return false;
	}
	if (IsValid(Root) && Root->GetWorld() == World)
	{
		return true;
	}
	if (Nodes.Num() > 0)
	{
		UE_LOG(LogLiveUnrealViewport, Warning,
			TEXT("The client's scene in UE was removed with the level or its root actor; the client is asked to send it again."));
		// Engine actors placed in this world outlive a deleted root: remove them too.
		DestroyNodes();
		bSceneLost = true;
	}
	FActorSpawnParameters Params;
	Params.Name = MakeUniqueObjectName(World->PersistentLevel, ALiveUnrealViewportRoot::StaticClass(), TEXT("LiveUnrealViewport"));
	Params.ObjectFlags = RF_Transient;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Root = World->SpawnActor<ALiveUnrealViewportRoot>(Params);
	if (!Root)
	{
		return false;
	}
#if WITH_EDITOR
	Root->SetActorLabel(TEXT("LiveUnrealViewport"), false);
	Root->SetFolderPath(TEXT("LiveUnrealViewport"));
#endif
	return true;
}

void FLuvSceneReplica::Apply(UWorld* World, const std::byte* Request, uint32 Bytes, LuvCoords::EMayaUp Up, FApplyResult& Out)
{
	const RequestHeader* Header = nullptr;
	bool bValid = false;
	RecordReader Reader = readRequest(Request, Bytes, Header, bValid);
	if (!bValid)
	{
		return;
	}
	FKeepLevelClean KeepClean(World);
	if (!EnsureRoot(World))
	{
		return;
	}
	if (Header->flags & kRequestFullSync)
	{
		DestroyNodes();
		Materials.Clear();
		bSceneLost = false;
	}
	Out.bFullSyncWanted = bSceneLost;

	bool bVisibilityChanged = false;
	bool bMaterialsChanged = false;
	RecordView Record;
	while (Reader.next(Record))
	{
		if (const TimeRecord* Time = Record.as<TimeRecord>())
		{
			MayaSeconds = Time->seconds;
		}
		else if (const NodeUpsertRecord* U = Record.as<NodeUpsertRecord>())
		{
			std::string_view Name;
			Reader.string(U->name, Name);
			const FUTF8ToTCHAR Converted(Name.data(), int32(Name.size()));
			Upsert(U->id, U->parentId, U->kind, U->flags, FString(Converted.Length(), Converted.Get()));
			bVisibilityChanged = true;
		}
		else if (const NodeRemoveRecord* R = Record.as<NodeRemoveRecord>())
		{
			if (Nodes.Contains(R->id))
			{
				Remove(R->id);
			}
			else
			{
				++Out.UnknownIds;
			}
		}
		else if (const TransformRecord* T = Record.as<TransformRecord>())
		{
			FNode* Node = Nodes.Find(T->id);
			if (!Node || !Node->Component)
			{
				++Out.UnknownIds;
				continue;
			}
			const FMatrix World4 = LuvCoords::MatrixToUE(T->world.m, Up);
			Node->Component->SetWorldTransform(FTransform(World4));
			const bool bVisible = T->visible != 0;
			bVisibilityChanged |= bVisible != Node->bVisible;
			Node->bVisible = bVisible;
		}
		else if (const MeshTopologyRecord* Topo = Record.as<MeshTopologyRecord>())
		{
			FNode* Node = Nodes.Find(Topo->id);
			ULuvMeshComponent* Mesh = Node ? Cast<ULuvMeshComponent>(Node->Component) : nullptr;
			if (!Mesh)
			{
				++Out.UnknownIds;
				continue;
			}
			if (!validMeshTopology(Reader, Record))
			{
				++Out.BadRecords;
				continue;
			}
			FLuvMeshTopologyData Data;
			LuvMeshConvert::Topology(Up, Topo->topologyHash, Topo->vertexCount, Reader.array<uint32>(Topo->indices),
				Reader.array<float>(Topo->uv0), Reader.array<MeshSection>(Topo->sections), Topo->bboxMin, Topo->bboxMax, Data,
				Reader.array<float>(Topo->uv1), Reader.array<float>(Topo->colors));
			Mesh->SetTopology(MoveTemp(Data));
			bMaterialsChanged = true;
		}
		else if (const MeshFrameRecord* Frame = Record.as<MeshFrameRecord>())
		{
			FNode* Node = Nodes.Find(Frame->id);
			ULuvMeshComponent* Mesh = Node ? Cast<ULuvMeshComponent>(Node->Component) : nullptr;
			if (!Mesh)
			{
				++Out.UnknownIds;
				continue;
			}
			if (!Mesh->HasTopology() || Mesh->GetTopologyHash() != Frame->topologyHash ||
				Mesh->GetTopology().NumVertices != Frame->vertexCount)
			{
				Out.TopologyWanted.AddUnique(Frame->id);  // the frame is dropped
				continue;
			}
			if (!validMeshFrame(Reader, Record, uint32(Mesh->GetTopology().Indices.Num())))
			{
				++Out.BadRecords;
				continue;
			}
			FLuvMeshFrameData Data;
			LuvMeshConvert::Frame(Up, Frame->topologyHash, Frame->vertexCount, Reader.array<float>(Frame->positions),
				Reader.array<float>(Frame->normals), Reader.array<float>(Frame->tangents), Reader.array<uint32>(Frame->indices), Data);
			if (!(Frame->flags & kMeshFrameHasTangents))
			{
				const FLuvMeshTopologyData& Topology = Mesh->GetTopology();
				const TArray<uint32>& Triangles = Data.Indices.IsEmpty() ? Topology.Indices : Data.Indices;
				LuvMeshConvert::UvTangents(Topology.UV0, Triangles, Data);
			}
			Mesh->ApplyFrame(MoveTemp(Data));
			// M_LuvDefault reads custom primitive data 0: 1 = the vertex colors
			// replace the material's color, 0 = they multiply it.
			const float Overwrite = (Frame->flags & kMeshFrameColorsOverwrite) && !Mesh->GetTopology().Colors.IsEmpty() ? 1.0f : 0.0f;
			const TArray<float>& Custom = Mesh->GetCustomPrimitiveData().Data;
			if (Custom.IsEmpty() || Custom[0] != Overwrite)
			{
				Mesh->SetCustomPrimitiveDataFloat(0, Overwrite);
			}
		}
		else if (Record.type == RecordType::Light)
		{
			// Read by size (1.2 senders write a shorter record).
			LightRecord L{};
			readLight(Record, L);
			FNode* Node = Nodes.Find(L.id);
			if (!Node || !Node->Component || Node->Kind != uint32(NodeKind::Light))
			{
				++Out.UnknownIds;
				continue;
			}
			if (!validLight(Reader, Record))
			{
				++Out.BadRecords;
				continue;
			}
			ApplyLight(L.id, *Node, LuvLights::Read(Reader, Record), Up, Out);
		}
		else if (const EngineActorRecord* A = Record.as<EngineActorRecord>())
		{
			FNode* Node = Nodes.Find(A->id);
			if (!Node || !Node->Component || Node->Kind != uint32(NodeKind::EngineActor))
			{
				++Out.UnknownIds;
				continue;
			}
			if (!stringInRecord(Reader, Record, A->assetPath) || !readParams(Reader, Record, A->props, [](const Param&) {}))
			{
				++Out.BadRecords;
				continue;
			}
			std::string_view Path;
			Reader.string(A->assetPath, Path);
			ApplyEngineActor(A->id, *Node, LuvProperties::ToString(Path), LuvProperties::ReadParams(Reader, Record, A->props), Out);
		}
		else if (const LevelActorRecord* L = Record.as<LevelActorRecord>())
		{
			FNode* Node = Nodes.Find(L->id);
			if (!Node || Node->Kind != uint32(NodeKind::LevelActor))
			{
				++Out.UnknownIds;
				continue;
			}
			if (!validLevelActor(Reader, Record))
			{
				++Out.BadRecords;
				continue;
			}
			std::string_view Guid, Path;
			Reader.string(L->actorGuid, Guid);
			Reader.string(L->actorPath, Path);
			Node->LevelGuid = LuvProperties::ToString(Guid);
			Node->LevelPath = LuvProperties::ToString(Path);
			Node->LevelFlags = L->flags;
		}
		else if (const GpuCacheRecord* G = Record.as<GpuCacheRecord>())
		{
			FNode* Node = Nodes.Find(G->id);
			if (!Node || !Node->Component || Node->Kind != uint32(NodeKind::GpuCache))
			{
				++Out.UnknownIds;
				continue;
			}
			if (!validGpuCache(Reader, Record))
			{
				++Out.BadRecords;
				continue;
			}
			std::string_view File, GeometryPath;
			Reader.string(G->filePath, File);
			Reader.string(G->geometryPath, GeometryPath);
			ApplyGpuCache(G->id, *Node, LuvProperties::ToString(File), LuvProperties::ToString(GeometryPath), Out);
		}
		else if (Record.as<MaterialSlotRecord>())
		{
			ApplySlot(Reader, Record, Out);
			bMaterialsChanged = true;
		}
	}
	bMaterialsChanged |= UpdateGpuCaches(Up);
	if (Reader.error())
	{
		UE_LOG(LogLiveUnrealViewport, Warning, TEXT("Request %llu has a malformed record list; the rest was skipped."),
			(unsigned long long)Header->seq);
	}

	// A child may have arrived before its parent; attach it now.
	for (TPair<uint64, FNode>& Pair : Nodes)
	{
		FNode& Node = Pair.Value;
		const FNode* Parent = Node.ParentId ? Nodes.Find(Node.ParentId) : nullptr;
		if (Parent && Node.Component && Node.Component->GetAttachParent() != Parent->Component)
		{
			AttachToParent(Pair.Key, Node);
		}
	}
	if (bVisibilityChanged)
	{
		RefreshVisibility();
	}
	if (bMaterialsChanged)
	{
		AssignMaterials();
	}
	Out.MaterialInfos = Materials.TakeInfos();
	Out.SlotProblems = Materials.TakeProblems();
	if (Out.BadRecords > 0)
	{
		UE_LOG(LogLiveUnrealViewport, Warning, TEXT("Request %llu: %d mesh, light, engine actor or material slot record(s) failed the checks and were dropped."),
			(unsigned long long)Header->seq, Out.BadRecords);
	}
	if (Out.UnknownIds > 0)
	{
		UE_LOG(LogLiveUnrealViewport, Verbose, TEXT("Request %llu named %d unknown node(s)."),
			(unsigned long long)Header->seq, Out.UnknownIds);
	}
}

void FLuvSceneReplica::Upsert(uint64 Id, uint64 ParentId, uint32 Kind, uint32 Flags, const FString& Name)
{
	if (ParentId == Id)
	{
		ParentId = 0;  // a node cannot be its own parent: it goes under the root
	}
	FNode* Existing = Nodes.Find(Id);
	if (Existing && Existing->Kind != Kind)
	{
		Remove(Id);
		Existing = nullptr;
	}
	if (Existing)
	{
		Existing->MayaName = Name;
		if (Existing->ParentId != ParentId)
		{
			Existing->ParentId = ParentId;
			AttachToParent(Id, *Existing);
		}
		if (Existing->Flags != Flags)
		{
			Existing->Flags = Flags;
			ApplyFlags(*Existing);
		}
		return;
	}

	const bool bMesh = Kind == uint32(NodeKind::Mesh) || Kind == uint32(NodeKind::GpuCache);
	UClass* Class = bMesh ? ULuvMeshComponent::StaticClass() : USceneComponent::StaticClass();
	USceneComponent* Component = NewObject<USceneComponent>(Root, Class, ComponentName(Root, Class, Name), RF_Transient);
	Component->SetMobility(EComponentMobility::Movable);
	Component->SetupAttachment(Root->GetRootComponent());
	Component->RegisterComponent();
	Root->AddInstanceComponent(Component);

	FNode& Node = Nodes.Add(Id);
	Node.ParentId = ParentId;
	Node.Kind = Kind;
	Node.MayaName = Name;
	Node.Component = Component;
	Node.Flags = Flags;
	AttachToParent(Id, Node);
	ApplyFlags(Node);
}

void FLuvSceneReplica::ApplyFlags(FNode& Node)
{
	// Without channel bits: UE's default, channel 0 only.
	const uint32 F = Node.Flags;
	const bool bSet = (F & kNodeLightingChannels) != 0;
	const bool C0 = bSet ? (F & kNodeLightingChannel0) != 0 : true;
	const bool C1 = bSet && (F & kNodeLightingChannel1) != 0;
	const bool C2 = bSet && (F & kNodeLightingChannel2) != 0;
	if (ULuvMeshComponent* Mesh = Cast<ULuvMeshComponent>(Node.Component))
	{
		Mesh->SetMayaCollision((F & kNodeCollision) != 0);
		const FLightingChannels& Now = Mesh->LightingChannels;
		if (Now.bChannel0 != C0 || Now.bChannel1 != C1 || Now.bChannel2 != C2)
		{
			Mesh->SetLightingChannels(C0, C1, C2);
		}
	}
	if (Node.Light)
	{
		const FLightingChannels& Now = Node.Light->LightingChannels;
		if (Now.bChannel0 != C0 || Now.bChannel1 != C1 || Now.bChannel2 != C2)
		{
			Node.Light->SetLightingChannels(C0, C1, C2);
		}
	}
}

namespace
{
template <class T>
std::span<const T> Span(const TArray<T>& Array)
{
	return std::span<const T>(Array.GetData(), size_t(Array.Num()));
}
}  // namespace

FLuvSceneReplica::FCacheFile& FLuvSceneReplica::OpenCacheFile(const FString& File)
{
	FCacheFile& Entry = CacheFiles.FindOrAdd(File);
	if (!Entry.Cache)
	{
		Entry.Cache = MakeUnique<FLuvAbcCache>();
		Entry.Stamp = IFileManager::Get().GetTimeStamp(*File);
		Entry.Cache->Open(File, Entry.Error);
		Entry.ReadFrame = INDEX_NONE;
	}
	return Entry;
}

void FLuvSceneReplica::ApplyGpuCache(uint64 Id, FNode& Node, const FString& File, const FString& GeometryPath, FApplyResult& Out)
{
	Node.CacheFile = File;
	Node.CacheFrame = INDEX_NONE;
	const FCacheFile& Entry = OpenCacheFile(File);
	if (!Entry.Cache->IsOpen())
	{
		Out.NodeErrors.Add({Id, 2, FString::Printf(TEXT("the GPU cache is not shown in UE: %s"), *Entry.Error)});
	}
	else if (!GeometryPath.IsEmpty() && GeometryPath != TEXT("|"))
	{
		Out.NodeErrors.Add({Id, 4, FString::Printf(TEXT("UE shows the whole GPU cache file, not only %s"), *GeometryPath)});
	}
}

bool FLuvSceneReplica::UpdateGpuCaches(LuvCoords::EMayaUp Up)
{
	bool bNewTopology = false;
	for (TPair<uint64, FNode>& Pair : Nodes)
	{
		FNode& Node = Pair.Value;
		ULuvMeshComponent* Mesh = Node.Kind == uint32(NodeKind::GpuCache) ? Cast<ULuvMeshComponent>(Node.Component) : nullptr;
		FCacheFile* Entry = Mesh ? CacheFiles.Find(Node.CacheFile) : nullptr;
		if (!Entry || !Entry->Cache || !Entry->Cache->IsOpen())
		{
			continue;
		}
		const int32 FrameIndex = Entry->Cache->FrameIndexAt(MayaSeconds);
		if (FrameIndex == Node.CacheFrame && Up == Node.CacheUp)
		{
			continue;
		}
		if (Entry->ReadFrame != FrameIndex)
		{
			Entry->bReadOk = Entry->Cache->ReadAt(MayaSeconds, Entry->Frame);
			Entry->ReadFrame = FrameIndex;
		}
		Node.CacheFrame = FrameIndex;
		Node.CacheUp = Up;
		if (!Entry->bReadOk)
		{
			continue;
		}
		const FLuvAbcFrame& Frame = Entry->Frame;
		// The axes are part of what the topology holds (its bounds).
		const uint64 TopologyHash = Frame.TopologyHash ^ (Up == LuvCoords::EMayaUp::Z ? 0x9E3779B97F4A7C15ull : 0ull);
		if (!Mesh->HasTopology() || Mesh->GetTopologyHash() != TopologyHash)
		{
			const MeshSection Section{0, 0, uint32(Frame.Indices.Num())};
			FLuvMeshTopologyData Topology;
			LuvMeshConvert::Topology(Up, TopologyHash, Frame.NumVertices, Span(Frame.Indices), Span(Frame.UV0),
				std::span<const MeshSection>(&Section, 1), Frame.BoundsMin, Frame.BoundsMax, Topology);
			Mesh->SetTopology(MoveTemp(Topology));
			bNewTopology = true;
		}
		FLuvMeshFrameData Data;
		LuvMeshConvert::Frame(Up, TopologyHash, Frame.NumVertices, Span(Frame.Positions), Span(Frame.Normals), {}, {}, Data);
		LuvMeshConvert::UvTangents(Mesh->GetTopology().UV0, Mesh->GetTopology().Indices, Data);
		Mesh->ApplyFrame(MoveTemp(Data));
	}
	return bNewTopology;
}

void FLuvSceneReplica::ReloadMissingMaterials()
{
	if (Materials.ReloadMissing() > 0)
	{
		AssignMaterials();
	}
}

void FLuvSceneReplica::ReloadChangedCacheFiles()
{
	for (TPair<FString, FCacheFile>& Pair : CacheFiles)
	{
		FCacheFile& Entry = Pair.Value;
		const FDateTime Stamp = IFileManager::Get().GetTimeStamp(*Pair.Key);
		if (Stamp == Entry.Stamp)
		{
			continue;
		}
		// Opened in place (the map is being walked).
		Entry.Cache = MakeUnique<FLuvAbcCache>();
		Entry.Stamp = Stamp;
		Entry.Error.Reset();
		Entry.Cache->Open(Pair.Key, Entry.Error);
		Entry.ReadFrame = INDEX_NONE;
		for (TPair<uint64, FNode>& Node : Nodes)
		{
			if (Node.Value.CacheFile == Pair.Key)
			{
				Node.Value.CacheFrame = INDEX_NONE;
			}
		}
	}
}

void FLuvSceneReplica::AttachToParent(uint64 Id, FNode& Node)
{
	if (!Node.Component)
	{
		return;
	}
	const FNode* Parent = Node.ParentId ? Nodes.Find(Node.ParentId) : nullptr;
	USceneComponent* ParentComponent = Parent && Parent->Component ? Parent->Component.Get() : Root->GetRootComponent();
	if (Node.Kind == uint32(NodeKind::Mesh) || Node.Kind == uint32(NodeKind::Light) || Node.Kind == uint32(NodeKind::GpuCache) ||
		Node.Kind == uint32(NodeKind::LevelActor))
	{
		// A shape sits exactly where its transform is.
		Node.Component->AttachToComponent(ParentComponent, FAttachmentTransformRules::SnapToTargetIncludingScale);
	}
	else
	{
		Node.Component->AttachToComponent(ParentComponent, FAttachmentTransformRules::KeepWorldTransform);
	}
}

TArray<FLuvSceneReplica::FLevelActorNode> FLuvSceneReplica::LevelActorNodes() const
{
	TArray<FLevelActorNode> Out;
	for (const TPair<uint64, FNode>& Pair : Nodes)
	{
		const FNode& Node = Pair.Value;
		if (Node.Kind != uint32(NodeKind::LevelActor) || Node.LevelGuid.IsEmpty() || !Node.Component)
		{
			continue;
		}
		FLevelActorNode& L = Out.AddDefaulted_GetRef();
		L.Id = Pair.Key;
		L.Guid = Node.LevelGuid;
		L.Path = Node.LevelPath;
		L.Flags = Node.LevelFlags;
		L.World = Node.Component->GetComponentTransform();
	}
	return Out;
}

void FLuvSceneReplica::Remove(uint64 Id)
{
	// The node and everything under it, gathered with one child map and no
	// recursion: a parent cycle in the records cannot loop.
	TMultiMap<uint64, uint64> ChildrenOf;
	for (const TPair<uint64, FNode>& Pair : Nodes)
	{
		if (Pair.Value.ParentId != Pair.Key)
		{
			ChildrenOf.Add(Pair.Value.ParentId, Pair.Key);
		}
	}
	TArray<uint64> Pending = {Id};
	TSet<uint64> Seen = {Id};
	for (int32 Index = 0; Index < Pending.Num(); ++Index)
	{
		TArray<uint64> Children;
		ChildrenOf.MultiFind(Pending[Index], Children);
		for (const uint64 Child : Children)
		{
			bool bAlready = false;
			Seen.Add(Child, &bAlready);
			if (!bAlready)
			{
				Pending.Add(Child);
			}
		}
	}
	for (int32 Index = Pending.Num() - 1; Index >= 0; --Index)
	{
		if (FNode* Node = Nodes.Find(Pending[Index]))
		{
			DestroyNode(*Node);
			Nodes.Remove(Pending[Index]);
		}
	}
}

void FLuvSceneReplica::DestroyNode(FNode& Node)
{
	LuvEngineActors::Destroy(Node.Actor);
	Node.Actor = nullptr;
	for (USceneComponent* Component : {static_cast<USceneComponent*>(Node.Light.Get()), Node.Component.Get()})
	{
		if (IsValid(Component))
		{
			if (IsValid(Root))
			{
				Root->RemoveInstanceComponent(Component);
			}
			Component->DestroyComponent();
		}
	}
	Node.Light = nullptr;
	Node.Component = nullptr;
}

void FLuvSceneReplica::RefreshVisibility()
{
	TMap<uint64, bool> Effective;
	TFunction<bool(uint64)> Resolve = [&](uint64 Id) -> bool
	{
		if (const bool* Known = Effective.Find(Id))
		{
			return *Known;
		}
		const FNode* Node = Nodes.Find(Id);
		if (!Node)
		{
			return true;
		}
		Effective.Add(Id, Node->bVisible);  // guards against a parent cycle
		const bool bResult = Node->bVisible && (Node->ParentId == 0 || Resolve(Node->ParentId));
		Effective.Add(Id, bResult);
		return bResult;
	};
	for (TPair<uint64, FNode>& Pair : Nodes)
	{
		if (Pair.Value.Component)
		{
			// A light node's light component is its child.
			const bool bVisible = Resolve(Pair.Key);
			Pair.Value.Component->SetVisibility(bVisible, Pair.Value.Light != nullptr);
			LuvEngineActors::SetHidden(Pair.Value.Actor, !bVisible);
		}
	}
}

void FLuvSceneReplica::DestroyNodes()
{
	for (TPair<uint64, FNode>& Pair : Nodes)
	{
		DestroyNode(Pair.Value);
	}
	Nodes.Empty();
}

void FLuvSceneReplica::Clear()
{
	UWorld* World = IsValid(Root) ? Root->GetWorld() : nullptr;
	FKeepLevelClean KeepClean(World);
	DestroyNodes();
	Materials.Clear();
	CacheFiles.Empty();
	bSceneLost = false;
	if (IsValid(Root) && World)
	{
		World->DestroyActor(Root);
	}
	Root = nullptr;
}
