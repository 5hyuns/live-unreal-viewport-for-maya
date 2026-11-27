// Automation tests for the streamed-mesh conversion (no GPU needed). Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.Mesh" -testexit="Automation Test Queue Empty"
#include "LuvMeshData.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

using LuvCoords::EMayaUp;
using luv::protocol::MeshSection;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMeshTopologyTest, "LiveUnrealViewport.Mesh.Topology", LUV_TEST_FLAGS)
bool FLuvMeshTopologyTest::RunTest(const FString& Parameters)
{
	// A quad in Maya's XZ plane (Y-up), two triangles, two sections.
	const uint32 Indices[6] = {0, 1, 2, 2, 1, 3};
	const float UV[8] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.25f};
	const MeshSection Sections[2] = {{11, 0, 3}, {22, 3, 3}};
	const float Min[3] = {-1.0f, 0.0f, -2.0f};
	const float Max[3] = {1.0f, 0.5f, 2.0f};
	FLuvMeshTopologyData Out;
	LuvMeshConvert::Topology(EMayaUp::Y, 0x1234, 4, Indices, UV, Sections, Min, Max, Out);

	TestEqual(TEXT("hash"), Out.Hash, uint64(0x1234));
	TestEqual(TEXT("vertex count"), Out.NumVertices, 4u);
	// Index order is kept.
	for (int32 I = 0; I < 6; ++I)
	{
		TestEqual(*FString::Printf(TEXT("index %d"), I), Out.Indices[I], Indices[I]);
	}
	// V runs the other way in UE.
	TestTrue(TEXT("uv 0"), Out.UV0[0].Equals(FVector2f(0.0f, 1.0f)));
	TestTrue(TEXT("uv 3"), Out.UV0[3].Equals(FVector2f(1.0f, 0.75f)));
	TestEqual(TEXT("sections"), Out.Sections.Num(), 2);
	TestEqual(TEXT("section 1 slot"), Out.Sections[1].SlotId, uint64(22));
	TestEqual(TEXT("section 1 first"), Out.Sections[1].FirstIndex, 3u);
	// Y-up (x, y, z) -> (x, z, y).
	TestTrue(TEXT("bounds min"), Out.LocalBounds.Min.Equals(FVector3f(-1.0f, -2.0f, 0.0f)));
	TestTrue(TEXT("bounds max"), Out.LocalBounds.Max.Equals(FVector3f(1.0f, 2.0f, 0.5f)));

	// Z-up negates y, so the box corners swap on that axis.
	FLuvMeshTopologyData OutZ;
	LuvMeshConvert::Topology(EMayaUp::Z, 1, 4, Indices, UV, Sections, Min, Max, OutZ);
	TestTrue(TEXT("z-up bounds min"), OutZ.LocalBounds.Min.Equals(FVector3f(-1.0f, -0.5f, -2.0f)));
	TestTrue(TEXT("z-up bounds max"), OutZ.LocalBounds.Max.Equals(FVector3f(1.0f, 0.0f, 2.0f)));
	TestTrue(TEXT("no UV1 or colors when none were sent"), Out.UV1.IsEmpty() && Out.Colors.IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMeshUv1ColorsTest, "LiveUnrealViewport.Mesh.Uv1Colors", LUV_TEST_FLAGS)
bool FLuvMeshUv1ColorsTest::RunTest(const FString& Parameters)
{
	const uint32 Indices[6] = {0, 1, 2, 2, 1, 3};
	const float UV[8] = {};
	const float UV1[8] = {0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.5f, 0.5f, 0.25f};
	const float Colors[16] = {1, 0, 0, 1,  0, 1, 0, 1,  0, 0, 1, 0.5f,  2.0f, -1.0f, 0.5f, 1};
	const MeshSection Sections[1] = {{11, 0, 6}};
	const float Min[3] = {}, Max[3] = {};
	FLuvMeshTopologyData Out;
	LuvMeshConvert::Topology(EMayaUp::Y, 1, 4, Indices, UV, Sections, Min, Max, Out, UV1, Colors);
	TestEqual(TEXT("one UV1 per vertex"), Out.UV1.Num(), 4);
	TestTrue(TEXT("UV1 V runs the other way"), Out.UV1[3].Equals(FVector2f(0.5f, 0.75f)));
	TestEqual(TEXT("one color per vertex"), Out.Colors.Num(), 4);
	TestEqual(TEXT("red"), Out.Colors[0], FColor(255, 0, 0, 255));
	TestEqual(TEXT("blue, alpha kept, no sRGB curve"), Out.Colors[2], FColor(0, 0, 255, 128));
	TestEqual(TEXT("clamped to 0..1, linear 0.5 stays 128"), Out.Colors[3], FColor(255, 0, 128, 255));

	FLuvMeshTopologyData Short;
	LuvMeshConvert::Topology(EMayaUp::Y, 1, 4, Indices, UV, Sections, Min, Max, Short, std::span<const float>(UV1, 6),
		std::span<const float>(Colors, 12));
	TestTrue(TEXT("arrays shorter than the vertex count are dropped"), Short.UV1.IsEmpty() && Short.Colors.IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMeshFrameTest, "LiveUnrealViewport.Mesh.Frame", LUV_TEST_FLAGS)
bool FLuvMeshFrameTest::RunTest(const FString& Parameters)
{
	const float Positions[9] = {1.0f, 2.0f, 3.0f, -4.0f, 0.0f, 5.0f, 0.0f, 10.0f, 0.0f};
	const float Normals[9] = {0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.6f, 0.8f, 0.0f};  // the second is not unit length
	const uint32 NewIndices[3] = {0, 1, 2};
	FLuvMeshFrameData Out;
	LuvMeshConvert::Frame(EMayaUp::Y, 7, 3, Positions, Normals, {}, NewIndices, Out);

	TestTrue(TEXT("position 0"), Out.Positions[0].Equals(FVector3f(1.0f, 3.0f, 2.0f)));
	TestTrue(TEXT("position 1"), Out.Positions[1].Equals(FVector3f(-4.0f, 5.0f, 0.0f)));
	TestTrue(TEXT("normal 0 (Maya up is UE up)"), Out.TangentZ[0].Equals(FVector3f(0.0f, 0.0f, 1.0f)));
	TestTrue(TEXT("normal 1 normalized"), Out.TangentZ[1].Equals(FVector3f(0.0f, 1.0f, 0.0f)));
	for (int32 V = 0; V < 3; ++V)
	{
		const FVector3f X = Out.TangentX[V], Y = Out.TangentY[V], Z = Out.TangentZ[V];
		TestTrue(*FString::Printf(TEXT("tangent %d unit"), V), FMath::IsNearlyEqual(X.Size(), 1.0f, 1e-5f));
		TestTrue(*FString::Printf(TEXT("tangent %d orthogonal"), V), FMath::Abs(FVector3f::DotProduct(X, Z)) < 1e-5f);
		TestTrue(*FString::Printf(TEXT("bitangent %d orthogonal"), V),
			FMath::Abs(FVector3f::DotProduct(Y, Z)) < 1e-5f && FMath::Abs(FVector3f::DotProduct(Y, X)) < 1e-5f);
	}
	TestTrue(TEXT("bounds"), Out.LocalBounds.Max.Equals(FVector3f(1.0f, 5.0f, 10.0f)));
	TestTrue(TEXT("indices kept"), Out.Indices.Num() == 3 && Out.Indices[1] == 1u && Out.Indices[2] == 2u);

	FLuvMeshFrameData NoIndices;
	LuvMeshConvert::Frame(EMayaUp::Y, 7, 3, Positions, Normals, {}, {}, NoIndices);
	TestEqual(TEXT("no indices when none were sent"), NoIndices.Indices.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMeshUvTangentTest, "LiveUnrealViewport.Mesh.UvTangents", LUV_TEST_FLAGS)
bool FLuvMeshUvTangentTest::RunTest(const FString& Parameters)
{
	// A flat quad in Maya's XZ plane facing +Y (UE: XY plane facing +Z).
	const float Positions[12] = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 0.0f, -1.0f};
	const float Normals[12] = {0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0};
	const uint32 Indices[6] = {0, 1, 2, 2, 1, 3};
	const MeshSection Sections[1] = {{1, 0, 6}};
	const float Min[3] = {0.0f, 0.0f, -1.0f};
	const float Max[3] = {1.0f, 0.0f, 0.0f};
	struct FCase
	{
		const TCHAR* Name;
		float UV[8];
		FVector3f U, V;  // expected TangentX and TangentY (UE space, UE's V runs down)
	};
	// Maya: +X is UE +X, Maya -Z is UE -Y. Maya's V runs up, UE's down.
	const FCase Cases[] = {
		{TEXT("u along x"), {0, 0, 1, 0, 0, 1, 1, 1}, FVector3f(1, 0, 0), FVector3f(0, 1, 0)},
		{TEXT("uv turned 90"), {0, 0, 0, 1, -1, 0, -1, 1}, FVector3f(0, 1, 0), FVector3f(-1, 0, 0)},
		{TEXT("u mirrored"), {1, 0, 0, 0, 1, 1, 0, 1}, FVector3f(-1, 0, 0), FVector3f(0, 1, 0)},
	};
	for (const FCase& C : Cases)
	{
		FLuvMeshTopologyData Topology;
		LuvMeshConvert::Topology(EMayaUp::Y, 1, 4, Indices, C.UV, Sections, Min, Max, Topology);
		FLuvMeshFrameData Frame;
		LuvMeshConvert::Frame(EMayaUp::Y, 1, 4, Positions, Normals, {}, {}, Frame);
		LuvMeshConvert::UvTangents(Topology.UV0, Topology.Indices, Frame);
		for (int32 V = 0; V < 4; ++V)
		{
			TestTrue(*FString::Printf(TEXT("%s: tangent %d is %s, got %s"), C.Name, V, *C.U.ToString(), *Frame.TangentX[V].ToString()),
				Frame.TangentX[V].Equals(C.U, 1e-4f));
			TestTrue(*FString::Printf(TEXT("%s: bitangent %d is %s, got %s"), C.Name, V, *C.V.ToString(), *Frame.TangentY[V].ToString()),
				Frame.TangentY[V].Equals(C.V, 1e-4f));
			TestTrue(*FString::Printf(TEXT("%s: normal %d kept"), C.Name, V), Frame.TangentZ[V].Equals(FVector3f(0, 0, 1)));
		}
	}

	// UVs that give no direction keep the made-up tangent.
	const float Flat[8] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
	FLuvMeshTopologyData Topology;
	LuvMeshConvert::Topology(EMayaUp::Y, 1, 4, Indices, Flat, Sections, Min, Max, Topology);
	FLuvMeshFrameData Frame;
	LuvMeshConvert::Frame(EMayaUp::Y, 1, 4, Positions, Normals, {}, {}, Frame);
	const FVector3f Before = Frame.TangentX[0];
	LuvMeshConvert::UvTangents(Topology.UV0, Topology.Indices, Frame);
	TestTrue(TEXT("degenerate uvs keep the tangent"), Frame.TangentX[0].Equals(Before));
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS
