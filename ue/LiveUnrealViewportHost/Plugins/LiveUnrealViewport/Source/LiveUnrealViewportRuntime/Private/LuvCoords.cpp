#include "LuvCoords.h"

namespace LuvCoords
{
FMatrix Basis(EMayaUp Up)
{
	if (Up == EMayaUp::Y)
	{
		return FMatrix(
			FPlane(1, 0, 0, 0),
			FPlane(0, 0, 1, 0),
			FPlane(0, 1, 0, 0),
			FPlane(0, 0, 0, 1));
	}
	return FMatrix(
		FPlane(1, 0, 0, 0),
		FPlane(0, -1, 0, 0),
		FPlane(0, 0, 1, 0),
		FPlane(0, 0, 0, 1));
}

FVector PointToUE(const FVector& P, EMayaUp Up)
{
	return Up == EMayaUp::Y ? FVector(P.X, P.Z, P.Y) : FVector(P.X, -P.Y, P.Z);
}

FVector3f VectorToUE(const FVector3f& V, EMayaUp Up)
{
	return Up == EMayaUp::Y ? FVector3f(V.X, V.Z, V.Y) : FVector3f(V.X, -V.Y, V.Z);
}

FMatrix FromMaya(const double M[4][4])
{
	FMatrix Out;
	for (int32 Row = 0; Row < 4; ++Row)
	{
		for (int32 Col = 0; Col < 4; ++Col)
		{
			Out.M[Row][Col] = M[Row][Col];
		}
	}
	return Out;
}

FMatrix MatrixToUE(const double MayaMatrix[4][4], EMayaUp Up)
{
	const FMatrix C = Basis(Up);  // C is its own inverse
	return C * FromMaya(MayaMatrix) * C;
}

void MatrixToMaya(const FMatrix& UeMatrix, EMayaUp Up, double Out[4][4])
{
	const FMatrix C = Basis(Up);
	const FMatrix M = C * UeMatrix * C;
	for (int32 Row = 0; Row < 4; ++Row)
	{
		for (int32 Col = 0; Col < 4; ++Col)
		{
			Out[Row][Col] = M.M[Row][Col];
		}
	}
}

FVector PointToMaya(const FVector& P, EMayaUp Up)
{
	return PointToUE(P, Up);  // the mapping is its own inverse
}

FCameraPose CameraToUE(const double CameraWorld[4][4], EMayaUp Up)
{
	const FVector MayaUp(CameraWorld[1][0], CameraWorld[1][1], CameraWorld[1][2]);
	const FVector MayaBack(CameraWorld[2][0], CameraWorld[2][1], CameraWorld[2][2]);
	const FVector MayaOrigin(CameraWorld[3][0], CameraWorld[3][1], CameraWorld[3][2]);

	const FVector Forward = PointToUE(-MayaBack, Up).GetSafeNormal();
	const FVector CamUp = PointToUE(MayaUp, Up).GetSafeNormal();

	FCameraPose Pose;
	Pose.Location = PointToUE(MayaOrigin, Up);
	Pose.Rotation = FRotationMatrix::MakeFromXZ(Forward, CamUp).Rotator();
	return Pose;
}

FMatrix ProjectionToUE(const double P[4][4], bool bOrtho, double NearClip, double FarClip)
{
	FMatrix Out(EForceInit::ForceInitToZero);
	Out.M[0][0] = P[0][0];
	Out.M[1][1] = P[1][1];
	if (!bOrtho)
	{
		// Maya: ndc.x = x * P00 / d - P20 (d = distance in front of the camera).
		// UE:   ndc.x = x * M00 / d + M20, so the off-center terms change sign.
		Out.M[2][0] = -P[2][0];
		Out.M[2][1] = -P[2][1];
		Out.M[2][3] = 1.0;
		Out.M[3][2] = NearClip;  // reversed Z, infinite far: z_ndc = near / d
		return Out;
	}
	// Orthographic: ndc.x = x * P00 + P30 in both; reversed Z between near and far.
	const double Range = FMath::Max(FarClip - NearClip, UE_DOUBLE_KINDA_SMALL_NUMBER);
	Out.M[2][2] = -1.0 / Range;
	Out.M[3][0] = P[3][0];
	Out.M[3][1] = P[3][1];
	Out.M[3][2] = FarClip / Range;
	Out.M[3][3] = 1.0;
	return Out;
}

FMatrix ViewRotationMatrixForPose(const FCameraPose& Pose)
{
	// UE's view space: x right, y up, z forward.
	const FMatrix AxisSwap(
		FPlane(0, 0, 1, 0),
		FPlane(1, 0, 0, 0),
		FPlane(0, 1, 0, 0),
		FPlane(0, 0, 0, 1));
	return FInverseRotationMatrix(Pose.Rotation) * AxisSwap;
}

FMatrix ViewMatrixForPose(const FCameraPose& Pose)
{
	return FTranslationMatrix(-Pose.Location) * ViewRotationMatrixForPose(Pose);
}

float HorizontalFovDegrees(const double P[4][4])
{
	const double Scale = FMath::Max(P[0][0], UE_DOUBLE_KINDA_SMALL_NUMBER);
	return float(FMath::RadiansToDegrees(2.0 * FMath::Atan(1.0 / Scale)));
}

double HorizontalFovDegreesFromLens(double FocalLengthMm, double FilmWidthMm)
{
	const double Focal = FMath::Max(FocalLengthMm, UE_DOUBLE_KINDA_SMALL_NUMBER);
	return FMath::RadiansToDegrees(2.0 * FMath::Atan(FilmWidthMm * 0.5 / Focal));
}

void CameraToMaya(const FCameraPose& Pose, EMayaUp Up, double Out[4][4])
{
	const FRotationMatrix Rotation(Pose.Rotation);
	// PointToUE only swaps or negates axes, so it is its own inverse.
	const FVector MayaBack = PointToUE(-Rotation.GetUnitAxis(EAxis::X), Up);
	const FVector MayaUp = PointToUE(Rotation.GetUnitAxis(EAxis::Z), Up);
	const FVector MayaRight = FVector::CrossProduct(MayaUp, MayaBack);  // x = y cross z
	const FVector Origin = PointToUE(Pose.Location, Up);
	const FVector Rows[4] = {MayaRight, MayaUp, MayaBack, Origin};
	for (int32 Row = 0; Row < 4; ++Row)
	{
		Out[Row][0] = Rows[Row].X;
		Out[Row][1] = Rows[Row].Y;
		Out[Row][2] = Rows[Row].Z;
		Out[Row][3] = Row == 3 ? 1.0 : 0.0;
	}
}

FLinearColor TextureTransform(float RepeatU, float RepeatV, float OffsetU, float OffsetV)
{
	// Maya v = 1 - UE v on both the mesh and the image side:
	// 1 - t = (1 - v) * RepeatV + OffsetV  ->  t = v * RepeatV + (1 - RepeatV - OffsetV).
	return FLinearColor(RepeatU, RepeatV, OffsetU, 1.0f - RepeatV - OffsetV);
}
}  // namespace LuvCoords
