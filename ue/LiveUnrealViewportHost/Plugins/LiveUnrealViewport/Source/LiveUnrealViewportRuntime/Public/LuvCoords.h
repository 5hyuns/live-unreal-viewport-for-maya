// LuvCoords - every conversion between Maya's and UE's conventions.
//
// Maya: right-handed, Y-up or Z-up, cm, row vectors (p' = p * M).
// UE:   left-handed, Z-up, cm, row vectors (p' = p * M).
//
// The protocol carries Maya's raw values; this file is the only place that
// converts them.
#pragma once

#include "CoreMinimal.h"

namespace LuvCoords
{
// Maya's world up axis, as sent in the View record (0 = Y, 1 = Z).
enum class EMayaUp : uint8
{
	Y = 0,
	Z = 1,
};

// The 4x4 basis change C (det = -1). C is its own inverse.
//   Y-up: (x, y, z) -> (x, z, y)
//   Z-up: (x, y, z) -> (x, -y, z)
LIVEUNREALVIEWPORTRUNTIME_API FMatrix Basis(EMayaUp Up);

LIVEUNREALVIEWPORTRUNTIME_API FVector PointToUE(const FVector& MayaPoint, EMayaUp Up);

// Directions and normals use the same mapping as points.
LIVEUNREALVIEWPORTRUNTIME_API FVector3f VectorToUE(const FVector3f& MayaVector, EMayaUp Up);

// Maya double[4][4] (row-major, row vectors) to FMatrix.
LIVEUNREALVIEWPORTRUNTIME_API FMatrix FromMaya(const double M[4][4]);

// World or local matrix: M_ue = C^-1 * M_maya * C.
LIVEUNREALVIEWPORTRUNTIME_API FMatrix MatrixToUE(const double MayaMatrix[4][4], EMayaUp Up);

// The other way: M_maya = C * M_ue * C^-1 (C is its own inverse).
LIVEUNREALVIEWPORTRUNTIME_API void MatrixToMaya(const FMatrix& UeMatrix, EMayaUp Up, double OutMayaMatrix[4][4]);

// A UE point or direction in Maya's axes (the same mapping as PointToUE).
LIVEUNREALVIEWPORTRUNTIME_API FVector PointToMaya(const FVector& UePoint, EMayaUp Up);

// Triangle index order needs no change: the reflection in the basis change
// turns Maya's front faces into the orientation UE draws as front faces.

struct FCameraPose
{
	FVector Location = FVector::ZeroVector;
	FRotator Rotation = FRotator::ZeroRotator;
};

// Maya camera world matrix (camera looks down its local -Z with +Y up) to a
// UE camera pose (looks down +X with +Z up).
LIVEUNREALVIEWPORTRUNTIME_API FCameraPose CameraToUE(const double CameraWorld[4][4], EMayaUp Up);

// Maya projection matrix (OpenGL-style clip space, camera looks down -Z) to
// a UE reversed-Z projection for UE view space (x right, y up, z forward).
// Perspective uses an infinite far plane; orthographic keeps Maya's far.
LIVEUNREALVIEWPORTRUNTIME_API FMatrix ProjectionToUE(const double MayaProjection[4][4], bool bOrtho, double NearClip, double FarClip);

// The rotation part of UE's view matrix for a pose (world axes -> UE view
// space: x right, y up, z forward). FSceneViewInitOptions takes this.
LIVEUNREALVIEWPORTRUNTIME_API FMatrix ViewRotationMatrixForPose(const FCameraPose& Pose);

// The view matrix UE builds for a camera pose (world -> UE view space).
LIVEUNREALVIEWPORTRUNTIME_API FMatrix ViewMatrixForPose(const FCameraPose& Pose);

// Horizontal field of view in degrees implied by a perspective projection
// (used by UE for LOD selection).
LIVEUNREALVIEWPORTRUNTIME_API float HorizontalFovDegrees(const double MayaProjection[4][4]);

// Horizontal field of view in degrees of a lens: focal length and film
// aperture width, both in mm.
LIVEUNREALVIEWPORTRUNTIME_API double HorizontalFovDegreesFromLens(double FocalLengthMm, double FilmWidthMm);

// A UE camera pose back to a Maya camera world matrix (rows: x right, y up,
// z back, origin; no scale). The inverse of CameraToUE for matrices without
// scale or shear.
LIVEUNREALVIEWPORTRUNTIME_API void CameraToMaya(const FCameraPose& Pose, EMayaUp Up, double OutCameraWorld[4][4]);

// A Maya texture placement (texture uv = uv * repeat + offset, in Maya's UVs
// where V runs up) for UE's UVs (V runs down): the returned (R, G) scale and
// (B, A) offset give the texture's UE uv from a mesh's UE uv.
LIVEUNREALVIEWPORTRUNTIME_API FLinearColor TextureTransform(float RepeatU, float RepeatV, float OffsetU, float OffsetV);
}  // namespace LuvCoords
