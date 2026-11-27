// Automation tests for LuvCoords. Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.Coords" -testexit="Automation Test Queue Empty"
#include "LuvCoords.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace
{
using LuvCoords::EMayaUp;


void ToDouble(const FMatrix& In, double Out[4][4])
{
	for (int32 R = 0; R < 4; ++R)
	{
		for (int32 C = 0; C < 4; ++C)
		{
			Out[R][C] = In.M[R][C];
		}
	}
}

FVector Row(const double M[4][4], int32 R)
{
	return FVector(M[R][0], M[R][1], M[R][2]);
}

// Maya camera world matrix looking from Eye at Target (right-handed, the
// camera looks down its local -Z with local +Y up).
FMatrix MayaLookAt(const FVector& Eye, const FVector& Target, const FVector& Up)
{
	const FVector Z = (Eye - Target).GetSafeNormal();
	const FVector X = FVector::CrossProduct(Up, Z).GetSafeNormal();  // right-handed cross
	const FVector Y = FVector::CrossProduct(Z, X);
	FMatrix M = FMatrix::Identity;
	M.SetAxis(0, X);
	M.SetAxis(1, Y);
	M.SetAxis(2, Z);
	M.SetOrigin(Eye);
	return M;
}

// FVector::CrossProduct is the plain component formula, so it serves for
// right-handed Maya math too.

// OpenGL-style perspective as Maya reports it; Ox/Oy shift the image (film offset).
FMatrix MayaPerspective(double Sx, double Sy, double Ox, double Oy, double N, double F)
{
	FMatrix P(EForceInit::ForceInitToZero);
	P.M[0][0] = Sx;
	P.M[1][1] = Sy;
	P.M[2][0] = Ox;
	P.M[2][1] = Oy;
	P.M[2][2] = -(F + N) / (F - N);
	P.M[2][3] = -1.0;
	P.M[3][2] = -2.0 * F * N / (F - N);
	return P;
}

FMatrix MayaOrtho(double Width, double Height, double Tx, double N, double F)
{
	FMatrix P(EForceInit::ForceInitToZero);
	P.M[0][0] = 2.0 / Width;
	P.M[1][1] = 2.0 / Height;
	P.M[2][2] = -2.0 / (F - N);
	P.M[3][0] = Tx;
	P.M[3][2] = -(F + N) / (F - N);
	P.M[3][3] = 1.0;
	return P;
}

FVector2D ToPixels(const FVector4& Clip, double W, double H)
{
	const double Nx = Clip.X / Clip.W;
	const double Ny = Clip.Y / Clip.W;
	return FVector2D((Nx * 0.5 + 0.5) * W, (0.5 - Ny * 0.5) * H);
}

// Projects world points with Maya's matrices and with the converted UE
// camera, and checks they land on the same pixel.
bool CheckProjection(FAutomationTestBase& Test, const TCHAR* What, EMayaUp Up, const FMatrix& MayaCamera,
	const FMatrix& MayaProj, bool bOrtho, double N, double F, const TArray<FVector>& MayaPoints)
{
	const double W = 1920.0;
	const double H = 1080.0;
	double CamD[4][4];
	double ProjD[4][4];
	ToDouble(MayaCamera, CamD);
	ToDouble(MayaProj, ProjD);

	const LuvCoords::FCameraPose Pose = LuvCoords::CameraToUE(CamD, Up);
	const FMatrix UeViewProj = LuvCoords::ViewMatrixForPose(Pose) * LuvCoords::ProjectionToUE(ProjD, bOrtho, N, F);
	const FMatrix MayaViewProj = MayaCamera.Inverse() * MayaProj;

	bool bOk = true;
	for (const FVector& P : MayaPoints)
	{
		const FVector2D A = ToPixels(MayaViewProj.TransformFVector4(FVector4(P, 1.0)), W, H);
		const FVector2D B = ToPixels(UeViewProj.TransformFVector4(FVector4(LuvCoords::PointToUE(P, Up), 1.0)), W, H);
		if (!A.Equals(B, 0.01))
		{
			Test.AddError(FString::Printf(TEXT("%s: point %s maps to Maya px %s but UE px %s"), What, *P.ToString(),
				*A.ToString(), *B.ToString()));
			bOk = false;
		}
	}
	return bOk;
}

TArray<FVector> PointsAround(const FVector& Center, double Spread)
{
	TArray<FVector> Points;
	for (int32 I = 0; I < 8; ++I)
	{
		Points.Add(Center + FVector((I & 1) ? Spread : -Spread, (I & 2) ? Spread * 0.6 : -Spread * 0.4,
								(I & 4) ? Spread * 0.3 : -Spread * 0.7));
	}
	return Points;
}
}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCoordsBasisTest, "LiveUnrealViewport.Coords.Basis", LUV_TEST_FLAGS)
bool FLuvCoordsBasisTest::RunTest(const FString& Parameters)
{
	// Y-up: X stays, Maya up (+Y) becomes UE up (+Z), Maya +Z becomes UE +Y.
	TestEqual(TEXT("Y-up X"), LuvCoords::PointToUE(FVector(1, 0, 0), EMayaUp::Y), FVector(1, 0, 0));
	TestEqual(TEXT("Y-up Y"), LuvCoords::PointToUE(FVector(0, 1, 0), EMayaUp::Y), FVector(0, 0, 1));
	TestEqual(TEXT("Y-up Z"), LuvCoords::PointToUE(FVector(0, 0, 1), EMayaUp::Y), FVector(0, 1, 0));
	// Z-up: only Y flips.
	TestEqual(TEXT("Z-up X"), LuvCoords::PointToUE(FVector(1, 0, 0), EMayaUp::Z), FVector(1, 0, 0));
	TestEqual(TEXT("Z-up Y"), LuvCoords::PointToUE(FVector(0, 1, 0), EMayaUp::Z), FVector(0, -1, 0));
	TestEqual(TEXT("Z-up Z"), LuvCoords::PointToUE(FVector(0, 0, 1), EMayaUp::Z), FVector(0, 0, 1));

	for (EMayaUp Up : {EMayaUp::Y, EMayaUp::Z})
	{
		const FMatrix C = LuvCoords::Basis(Up);
		TestEqual(TEXT("det(C) = -1"), C.Determinant(), -1.0);
		TestTrue(TEXT("C is its own inverse"), (C * C).Equals(FMatrix::Identity, 1e-12));
		TestEqual(TEXT("vectors map like points"),
			FVector(LuvCoords::VectorToUE(FVector3f(0.25f, -2.0f, 3.5f), Up)),
			LuvCoords::PointToUE(FVector(0.25, -2.0, 3.5), Up));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCoordsMatrixTest, "LiveUnrealViewport.Coords.Matrix", LUV_TEST_FLAGS)
bool FLuvCoordsMatrixTest::RunTest(const FString& Parameters)
{
	// A Maya world matrix with translation, rotation and non-uniform scale.
	const FMatrix MayaWorld = FScaleMatrix(FVector(1.5, 0.5, 2.0)) * FRotationMatrix(FRotator(20.0, 35.0, -10.0)) *
		FTranslationMatrix(FVector(120.0, -40.0, 300.0));
	double MayaD[4][4];
	ToDouble(MayaWorld, MayaD);

	for (EMayaUp Up : {EMayaUp::Y, EMayaUp::Z})
	{
		const FMatrix UeWorld = LuvCoords::MatrixToUE(MayaD, Up);
		// Transforming in Maya then converting equals converting then transforming in UE.
		for (const FVector& Local : {FVector(0, 0, 0), FVector(10, 0, 0), FVector(0, 20, -5), FVector(-7, 3, 11)})
		{
			const FVector A = LuvCoords::PointToUE(MayaWorld.TransformPosition(Local), Up);
			const FVector B = UeWorld.TransformPosition(LuvCoords::PointToUE(Local, Up));
			TestTrue(FString::Printf(TEXT("point %s"), *Local.ToString()), A.Equals(B, 1e-9));
		}
		// Conjugation keeps the determinant, so the result is a valid FTransform.
		TestTrue(TEXT("det preserved"), FMath::IsNearlyEqual(UeWorld.Determinant(), MayaWorld.Determinant(), 1e-9));
		const FTransform Xf(UeWorld);
		TestTrue(TEXT("FTransform round-trip"), Xf.ToMatrixWithScale().Equals(UeWorld, 1e-6));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCoordsCameraTest, "LiveUnrealViewport.Coords.Camera", LUV_TEST_FLAGS)
bool FLuvCoordsCameraTest::RunTest(const FString& Parameters)
{
	// Six axis-aligned Maya cameras (Y-up), each 500 cm from the origin looking at it.
	struct FCase
	{
		FVector Eye;
		FVector Up;
	};
	const FCase Cases[] = {
		{FVector(0, 0, 500), FVector(0, 1, 0)},   // front
		{FVector(0, 0, -500), FVector(0, 1, 0)},  // back
		{FVector(500, 0, 0), FVector(0, 1, 0)},   // side
		{FVector(-500, 0, 0), FVector(0, 1, 0)},
		{FVector(0, 500, 0), FVector(0, 0, -1)},  // top
		{FVector(0, -500, 0), FVector(0, 0, 1)},  // bottom
	};
	for (const FCase& Case : Cases)
	{
		const FMatrix Cam = MayaLookAt(Case.Eye, FVector::ZeroVector, Case.Up);
		double CamD[4][4];
		ToDouble(Cam, CamD);
		const LuvCoords::FCameraPose Pose = LuvCoords::CameraToUE(CamD, EMayaUp::Y);

		const FVector ExpectedForward = LuvCoords::PointToUE(-Row(CamD, 2), EMayaUp::Y);
		const FVector ExpectedUp = LuvCoords::PointToUE(Row(CamD, 1), EMayaUp::Y);
		const FRotationMatrix R(Pose.Rotation);
		const FString Name = FString::Printf(TEXT("camera at %s"), *Case.Eye.ToString());
		TestTrue(Name + TEXT(" location"), Pose.Location.Equals(LuvCoords::PointToUE(Case.Eye, EMayaUp::Y), 1e-6));
		TestTrue(Name + TEXT(" forward"), R.GetScaledAxis(EAxis::X).Equals(ExpectedForward, 1e-6));
		TestTrue(Name + TEXT(" up"), R.GetScaledAxis(EAxis::Z).Equals(ExpectedUp, 1e-6));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCoordsProjectionTest, "LiveUnrealViewport.Coords.Projection", LUV_TEST_FLAGS)
bool FLuvCoordsProjectionTest::RunTest(const FString& Parameters)
{
	const double N = 0.1;
	const double F = 100000.0;
	const double Sx = 1.0 / FMath::Tan(0.5 * 0.95);
	const double Sy = Sx * 1920.0 / 1080.0;

	// Y-up scene: camera up and to the side, looking at a point near the origin.
	const FMatrix CamY = MayaLookAt(FVector(400, 250, 700), FVector(20, 60, -30), FVector(0, 1, 0));
	const TArray<FVector> PointsY = PointsAround(FVector(20, 60, -30), 80.0);
	CheckProjection(*this, TEXT("Y-up symmetric"), EMayaUp::Y, CamY, MayaPerspective(Sx, Sy, 0, 0, N, F), false, N, F, PointsY);
	CheckProjection(*this, TEXT("Y-up film offset"), EMayaUp::Y, CamY, MayaPerspective(Sx, Sy, 0.12, -0.07, N, F), false, N, F, PointsY);
	CheckProjection(*this, TEXT("Y-up ortho"), EMayaUp::Y, CamY, MayaOrtho(600.0, 337.5, 0.05, N, 5000.0), true, N, 5000.0, PointsY);

	// Z-up scene.
	const FMatrix CamZ = MayaLookAt(FVector(-350, 600, 220), FVector(10, -20, 90), FVector(0, 0, 1));
	const TArray<FVector> PointsZ = PointsAround(FVector(10, -20, 90), 60.0);
	CheckProjection(*this, TEXT("Z-up symmetric"), EMayaUp::Z, CamZ, MayaPerspective(Sx, Sy, 0, 0, N, F), false, N, F, PointsZ);
	CheckProjection(*this, TEXT("Z-up film offset"), EMayaUp::Z, CamZ, MayaPerspective(Sx, Sy, -0.2, 0.1, N, F), false, N, F, PointsZ);
	CheckProjection(*this, TEXT("Z-up ortho"), EMayaUp::Z, CamZ, MayaOrtho(500.0, 281.25, -0.1, N, 5000.0), true, N, 5000.0, PointsZ);

	// Reversed-Z depth: a point at view distance d lands at z_ndc = near / d.
	double CamD[4][4];
	double ProjD[4][4];
	ToDouble(CamY, CamD);
	ToDouble(MayaPerspective(Sx, Sy, 0, 0, N, F), ProjD);
	const LuvCoords::FCameraPose Pose = LuvCoords::CameraToUE(CamD, EMayaUp::Y);
	const FMatrix ViewProj = LuvCoords::ViewMatrixForPose(Pose) * LuvCoords::ProjectionToUE(ProjD, false, N, F);
	const FVector Eye(400, 250, 700);
	const FVector Dir = (FVector(20, 60, -30) - Eye).GetSafeNormal();
	const double D = 500.0;
	const FVector4 Clip = ViewProj.TransformFVector4(FVector4(LuvCoords::PointToUE(Eye + Dir * D, EMayaUp::Y), 1.0));
	TestTrue(TEXT("reversed-Z depth"), FMath::IsNearlyEqual(Clip.Z / Clip.W, N / D, 1e-9));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCoordsTextureTransformTest, "LiveUnrealViewport.Coords.TextureTransform", LUV_TEST_FLAGS)
bool FLuvCoordsTextureTransformTest::RunTest(const FString& Parameters)
{
	// Maya texture uv = uv * repeat + offset with V up; UE flips V on both the
	// mesh and the image, so a UE uv maps through scale (R, G) and offset (B, A).
	const float Repeat[2] = {2.0f, 3.0f}, Offset[2] = {0.25f, 0.5f};
	const FLinearColor T = LuvCoords::TextureTransform(Repeat[0], Repeat[1], Offset[0], Offset[1]);
	for (const FVector2f Maya : {FVector2f(0.0f, 0.0f), FVector2f(0.3f, 0.8f), FVector2f(1.0f, 0.5f)})
	{
		const FVector2f MayaTex(Maya.X * Repeat[0] + Offset[0], Maya.Y * Repeat[1] + Offset[1]);
		const FVector2f Ue(Maya.X, 1.0f - Maya.Y);
		const FVector2f UeTex(Ue.X * T.R + T.B, Ue.Y * T.G + T.A);
		TestTrue(*FString::Printf(TEXT("uv (%g, %g)"), Maya.X, Maya.Y), UeTex.Equals(FVector2f(MayaTex.X, 1.0f - MayaTex.Y), 1e-5f));
	}
	TestTrue(TEXT("identity"), LuvCoords::TextureTransform(1, 1, 0, 0).Equals(FLinearColor(1, 1, 0, 0)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCoordsWindingTest, "LiveUnrealViewport.Coords.Winding", LUV_TEST_FLAGS)
bool FLuvCoordsWindingTest::RunTest(const FString& Parameters)
{
	// The basis change is a reflection (det = -1), so the component cross
	// product (p1 - p0) x (p2 - p0) of a Maya front face points against the
	// converted normal. That is the orientation UE draws as a front face (UE
	// culls the other side), so the index order is sent through unchanged.
	const FVector A(0, 0, 0), B(10, 0, 0), C(0, 10, 0);
	const FVector MayaNormal = FVector::CrossProduct(B - A, C - A).GetSafeNormal();  // +Z in Maya
	for (EMayaUp Up : {EMayaUp::Y, EMayaUp::Z})
	{
		const FVector P[3] = {LuvCoords::PointToUE(A, Up), LuvCoords::PointToUE(B, Up), LuvCoords::PointToUE(C, Up)};
		const FVector Normal = LuvCoords::PointToUE(MayaNormal, Up);

		const FVector Cross = FVector::CrossProduct(P[1] - P[0], P[2] - P[0]).GetSafeNormal();
		TestTrue(TEXT("the reflection reverses the cross product"), Cross.Equals(-Normal, 1e-9));
	}
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS
