// LuvMeshData - a streamed mesh in UE's convention, ready for upload.
//
// The conversion from the wire arrays (Maya values) to these structs is the
// only place mesh data changes convention: positions and normals through the
// basis change, V of the UVs flipped (Maya's V runs up, UE's runs down),
// colors clamped to 0..1 and kept linear.
// Triangle index order stays as Maya sends it.
#pragma once

#include <span>

#include "CoreMinimal.h"
#include "LuvCoords.h"
#include "LuvProtocolInclude.h"

struct FLuvMeshSection
{
	uint64 SlotId = 0;
	uint32 FirstIndex = 0;
	uint32 NumIndices = 0;
};

struct FLuvMeshTopologyData
{
	uint64 Hash = 0;
	uint32 NumVertices = 0;
	TArray<uint32> Indices;
	TArray<FVector2f> UV0;
	TArray<FVector2f> UV1;  // empty when Maya sent none
	TArray<FColor> Colors;  // linear values in 8 bits (no sRGB curve); empty when Maya sent none
	TArray<FLuvMeshSection> Sections;
	FBox3f LocalBounds = FBox3f(ForceInit);
};

struct FLuvMeshFrameData
{
	uint64 Hash = 0;
	TArray<FVector3f> Positions;
	TArray<FVector3f> TangentX;
	TArray<FVector3f> TangentY;
	TArray<FVector3f> TangentZ;  // the normal
	TArray<uint32> Indices;      // empty unless the triangles changed
	FBox3f LocalBounds = FBox3f(ForceInit);
};

namespace LuvMeshConvert
{
LIVEUNREALVIEWPORTRUNTIME_API void Topology(LuvCoords::EMayaUp Up, uint64 Hash, uint32 NumVertices,
	std::span<const uint32> Indices, std::span<const float> UV0, std::span<const luv::protocol::MeshSection> Sections,
	const float BoundsMin[3], const float BoundsMax[3], FLuvMeshTopologyData& Out,
	std::span<const float> UV1 = {}, std::span<const float> Colors = {});

// Tangents (float x 4 per vertex, w = bitangent sign in Maya's handedness)
// and Indices may be empty. Without tangents, a tangent orthogonal to each
// normal is made up.
LIVEUNREALVIEWPORTRUNTIME_API void Frame(LuvCoords::EMayaUp Up, uint64 Hash, uint32 NumVertices,
	std::span<const float> Positions, std::span<const float> Normals, std::span<const float> Tangents,
	std::span<const uint32> Indices, FLuvMeshFrameData& Out);

// Replaces Frame's tangents with ones that follow the UVs (UE's convention:
// TangentX along +U, TangentY along +V of UE's UVs), for a frame Maya sent
// without tangents, so tangent-space normal maps and anisotropy line up as on
// an imported static mesh. Each vertex sums the UV gradients of its triangles;
// a vertex whose UVs give no direction keeps the tangent it had.
LIVEUNREALVIEWPORTRUNTIME_API void UvTangents(TConstArrayView<FVector2f> UV0, TConstArrayView<uint32> Indices,
	FLuvMeshFrameData& Frame);

// A unit vector orthogonal to the unit vector N.
LIVEUNREALVIEWPORTRUNTIME_API FVector3f AnyTangent(const FVector3f& N);
}  // namespace LuvMeshConvert
