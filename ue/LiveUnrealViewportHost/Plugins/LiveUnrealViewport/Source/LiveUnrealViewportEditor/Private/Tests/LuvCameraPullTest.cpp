// Automation tests for UE's camera going back to Maya (-pullCamera) and for
// Maya's lens. Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.Camera" -testexit="Automation Test Queue Empty"
#include "Editor.h"
#include "LevelEditorViewport.h"
#include "LuvCameraPull.h"
#include "LuvCoords.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace LuvCameraPullTestHelpers
{
// A Maya camera world matrix: rotation Rx(ax) * Ry(ay) * Rz(az) in Maya's
// row-vector convention, then the origin.
void MayaCamera(double Ax, double Ay, double Az, const FVector& Origin, double Out[4][4])
{
	const FMatrix Rx(FPlane(1, 0, 0, 0), FPlane(0, FMath::Cos(Ax), FMath::Sin(Ax), 0),
		FPlane(0, -FMath::Sin(Ax), FMath::Cos(Ax), 0), FPlane(0, 0, 0, 1));
	const FMatrix Ry(FPlane(FMath::Cos(Ay), 0, -FMath::Sin(Ay), 0), FPlane(0, 1, 0, 0),
		FPlane(FMath::Sin(Ay), 0, FMath::Cos(Ay), 0), FPlane(0, 0, 0, 1));
	const FMatrix Rz(FPlane(FMath::Cos(Az), FMath::Sin(Az), 0, 0), FPlane(-FMath::Sin(Az), FMath::Cos(Az), 0, 0),
		FPlane(0, 0, 1, 0), FPlane(0, 0, 0, 1));
	const FMatrix R = Rx * Ry * Rz;
	for (int32 Row = 0; Row < 3; ++Row)
	{
		for (int32 Col = 0; Col < 4; ++Col)
		{
			Out[Row][Col] = R.M[Row][Col];
		}
	}
	Out[3][0] = Origin.X;
	Out[3][1] = Origin.Y;
	Out[3][2] = Origin.Z;
	Out[3][3] = 1.0;
}
}  // namespace LuvCameraPullTestHelpers

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCameraRoundTripTest, "LiveUnrealViewport.Camera.RoundTrip", LUV_TEST_FLAGS)
bool FLuvCameraRoundTripTest::RunTest(const FString&)
{
	using namespace LuvCameraPullTestHelpers;
	const double Angles[][3] = {{0, 0, 0}, {0.3, -1.1, 0.2}, {-1.4, 2.5, -0.7}, {0.9, 3.0, 1.2}};
	for (LuvCoords::EMayaUp Up : {LuvCoords::EMayaUp::Y, LuvCoords::EMayaUp::Z})
	{
		for (const auto& A : Angles)
		{
			double Maya[4][4];
			MayaCamera(A[0], A[1], A[2], FVector(123.5, -48.25, 990.0), Maya);
			const LuvCoords::FCameraPose Pose = LuvCoords::CameraToUE(Maya, Up);
			double Back[4][4];
			LuvCoords::CameraToMaya(Pose, Up, Back);
			double Worst = 0.0;
			for (int32 Row = 0; Row < 4; ++Row)
			{
				for (int32 Col = 0; Col < 4; ++Col)
				{
					const double Scale = Row == 3 ? 1000.0 : 1.0;  // origin in cm: relative error
					Worst = FMath::Max(Worst, FMath::Abs(Back[Row][Col] - Maya[Row][Col]) / Scale);
				}
			}
			TestTrue(FString::Printf(TEXT("Maya -> UE -> Maya (up %d, %.1f %.1f %.1f): worst %g"), int32(Up), A[0], A[1],
						 A[2], Worst),
				Worst < 1e-6);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCameraLensTest, "LiveUnrealViewport.Camera.LensFov", LUV_TEST_FLAGS)
bool FLuvCameraLensTest::RunTest(const FString&)
{
	// Maya's perspective projection with the film fitted horizontally:
	// P00 = 2 * focal / film width.
	const double Lenses[][2] = {{35.0, 36.0}, {50.0, 36.0}, {18.0, 23.76}, {85.0, 24.89}};
	for (const auto& L : Lenses)
	{
		double P[4][4] = {};
		P[0][0] = 2.0 * L[0] / L[1];
		P[1][1] = P[0][0] * 16.0 / 9.0;
		P[2][3] = -1.0;
		const double FromProjection = LuvCoords::HorizontalFovDegrees(P);
		const double FromLens = LuvCoords::HorizontalFovDegreesFromLens(L[0], L[1]);
		TestTrue(FString::Printf(TEXT("%.0f mm on %.2f mm: %.4f vs %.4f"), L[0], L[1], FromLens, FromProjection),
			FMath::Abs(FromLens - FromProjection) < 0.01);
	}
	TestTrue(TEXT("35 mm on 36 mm"), FMath::Abs(LuvCoords::HorizontalFovDegreesFromLens(35.0, 36.0) - 54.4322) < 1e-3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvCameraViewportTest, "LiveUnrealViewport.Camera.Viewport", LUV_TEST_FLAGS)
bool FLuvCameraViewportTest::RunTest(const FString&)
{
	FLevelEditorViewportClient* Client = nullptr;
	if (GEditor)
	{
		for (FLevelEditorViewportClient* Candidate : GEditor->GetLevelViewportClients())
		{
			if (Candidate && Candidate->IsPerspective())
			{
				Client = Candidate;
				break;
			}
		}
	}
	FLuvUeCamera Camera;
	if (!Client)
	{
		TestFalse(TEXT("no level viewport: nothing to pull"), LuvCameraPull::ActiveViewportCamera(Camera));
		AddInfo(TEXT("No perspective level viewport in this editor; the pose check runs only with one."));
		return true;
	}
	const FVector OldLocation = Client->GetViewLocation();
	const FRotator OldRotation = Client->GetViewRotation();
	Client->SetViewLocation(FVector(10, 20, 30));
	Client->SetViewRotation(FRotator(-15, 40, 0));
	const bool bGot = LuvCameraPull::ActiveViewportCamera(Camera);
	Client->SetViewLocation(OldLocation);
	Client->SetViewRotation(OldRotation);
	if (TestTrue(TEXT("camera found"), bGot) && Client == GCurrentLevelEditingViewportClient)
	{
		TestTrue(TEXT("location"), Camera.Pose.Location.Equals(FVector(10, 20, 30), 1e-6));
		TestTrue(TEXT("rotation"), Camera.Pose.Rotation.Equals(FRotator(-15, 40, 0), 1e-4));
	}
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS
