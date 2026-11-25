// Automation tests for baking a streamed mesh into a static mesh asset.
// Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.Bake" -testexit="Automation Test Queue Empty"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "LuvBake.h"
#include "LuvMeshComponent.h"
#include "LuvMaterialSlots.h"
#include "LuvMeshData.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/AutomationTest.h"
#include "StaticMeshAttributes.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace LuvBakeTestHelpers
{
UWorld* World()
{
	return GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
}

// A quad in two sections (one triangle each), already in UE space, placed
// at Location.
ULuvMeshComponent* MakeQuad(UWorld* InWorld, const FVector& Location, AActor*& OutOwner)
{
	FActorSpawnParameters Params;
	Params.ObjectFlags = RF_Transient;
	OutOwner = InWorld->SpawnActor<AActor>(AActor::StaticClass(), FTransform(Location), Params);
	ULuvMeshComponent* Mesh = NewObject<ULuvMeshComponent>(OutOwner, TEXT("quadShape"), RF_Transient);
	OutOwner->SetRootComponent(Mesh);
	Mesh->RegisterComponent();
	Mesh->SetWorldLocation(Location);

	FLuvMeshTopologyData Topology;
	Topology.Hash = 9;
	Topology.NumVertices = 4;
	Topology.Indices = {0, 1, 2, 2, 1, 3};
	Topology.UV0 = {FVector2f(0, 0), FVector2f(1, 0), FVector2f(0, 1), FVector2f(1, 1)};
	Topology.Sections = {{11, 0, 3}, {12, 3, 3}};
	Topology.LocalBounds = FBox3f(FVector3f(0, 0, 0), FVector3f(100, 100, 0));
	Mesh->SetTopology(MoveTemp(Topology));

	FLuvMeshFrameData Frame;
	Frame.Hash = 9;
	Frame.Positions = {FVector3f(0, 0, 0), FVector3f(100, 0, 0), FVector3f(0, 100, 0), FVector3f(100, 100, 7.5f)};
	Frame.TangentX.Init(FVector3f(1, 0, 0), 4);
	Frame.TangentY.Init(FVector3f(0, 1, 0), 4);
	Frame.TangentZ.Init(FVector3f(0, 0, 1), 4);
	Frame.LocalBounds = FBox3f(FVector3f(0, 0, 0), FVector3f(100, 100, 7.5f));
	Mesh->ApplyFrame(MoveTemp(Frame));
	return Mesh;
}
}  // namespace LuvBakeTestHelpers

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvBakeMeshTest, "LiveUnrealViewport.Bake.Mesh", LUV_TEST_FLAGS)
bool FLuvBakeMeshTest::RunTest(const FString& Parameters)
{
	using namespace LuvBakeTestHelpers;
	UWorld* InWorld = World();
	if (!TestNotNull(TEXT("editor world"), InWorld))
	{
		return false;
	}
	AActor* Owner = nullptr;
	ULuvMeshComponent* Mesh = MakeQuad(InWorld, FVector(300.0, 0.0, 50.0), Owner);

	FLuvBakeResult First = LuvBake::Bake(Mesh, TEXT("luvBakeTestQuad"), false);
	if (!TestTrue(TEXT("baked: ") + First.Error, First.Mesh != nullptr))
	{
		InWorld->DestroyActor(Owner);
		return false;
	}
	TestTrue(TEXT("asset folder"), First.Mesh->GetPathName().StartsWith(TEXT("/Game/LiveUnrealViewport/Baked/luvBakeTestQuad")));
	const FMeshDescription* Description = First.Mesh->GetMeshDescription(0);
	if (TestNotNull(TEXT("mesh description"), Description))
	{
		TestEqual(TEXT("vertices"), Description->Vertices().Num(), 4);
		TestEqual(TEXT("triangles"), Description->Triangles().Num(), 2);
		TestEqual(TEXT("sections"), Description->PolygonGroups().Num(), 2);
		FStaticMeshConstAttributes Attributes(*Description);
		const TVertexAttributesConstRef<FVector3f> Positions = Attributes.GetVertexPositions();
		bool bFound = false;
		for (const FVertexID V : Description->Vertices().GetElementIDs())
		{
			bFound |= Positions[V].Equals(FVector3f(100, 100, 7.5f), 0.01f);
		}
		TestTrue(TEXT("positions kept (within 0.01 cm)"), bFound);
	}
	TestEqual(TEXT("one material per section"), First.Mesh->GetStaticMaterials().Num(), 2);
	AStaticMeshActor* Placed = First.Actor.Get();
	if (TestNotNull(TEXT("placed actor"), Placed))
	{
		TestTrue(TEXT("actor at the mesh"), Placed->GetActorLocation().Equals(FVector(300.0, 0.0, 50.0), 0.01));
		TestTrue(TEXT("actor uses the asset"), Placed->GetStaticMeshComponent()->GetStaticMesh() == First.Mesh);
	}

	FLuvBakeResult Second = LuvBake::Bake(Mesh, TEXT("luvBakeTestQuad"), false);
	TestTrue(TEXT("second bake made"), Second.Mesh != nullptr);
	TestTrue(TEXT("second bake gets a new asset"), Second.Mesh && Second.Mesh != First.Mesh &&
		Second.Mesh->GetPathName() != First.Mesh->GetPathName());

	for (const FLuvBakeResult* R : {&First, &Second})
	{
		if (R->Actor.IsValid())
		{
			InWorld->DestroyActor(R->Actor.Get());
		}
		if (R->Mesh)
		{
			R->Mesh->ClearFlags(RF_Public | RF_Standalone);
			R->Mesh->MarkAsGarbage();
		}
	}
	InWorld->DestroyActor(Owner);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvBakeMaterialTest, "LiveUnrealViewport.Bake.SlotMaterials", LUV_TEST_FLAGS)
bool FLuvBakeMaterialTest::RunTest(const FString& Parameters)
{
	using namespace LuvBakeTestHelpers;
	UWorld* InWorld = World();
	if (!TestNotNull(TEXT("editor world"), InWorld))
	{
		return false;
	}
	AActor* Owner = nullptr;
	ULuvMeshComponent* Mesh = MakeQuad(InWorld, FVector(300.0, 0.0, 50.0), Owner);

	// Section 0: Maya's values and a static switch on a test material;
	// section 1: a saved material as is.
	FLuvMaterialSlots Slots;
	FLuvParam Rough;
	Rough.Name = TEXT("Rough");
	Rough.Kind = luv::protocol::ParamKind::Scalar;
	Rough.Value = FLinearColor(0.3f, 0, 0, 0);
	FLuvParam UseTint;
	UseTint.Name = TEXT("UseTint");
	UseTint.Kind = luv::protocol::ParamKind::Switch;
	UseTint.Value = FLinearColor(1.0f, 0, 0, 0);
	Slots.Apply(3, TEXT("/Game/LuvTests/Materials/M_LuvTestParams.M_LuvTestParams"), {UseTint, Rough}, FLinearColor::Gray);
	UMaterialInterface* Red = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/LuvTests/Materials/M_LuvTestRed.M_LuvTestRed"));
	if (!TestNotNull(TEXT("slot material"), Slots.Find(3)) || !TestNotNull(TEXT("red test material"), Red))
	{
		InWorld->DestroyActor(Owner);
		return false;
	}
	Mesh->SetMaterial(0, Slots.Find(3));
	Mesh->SetMaterial(1, Red);

	FLuvBakeResult R = LuvBake::Bake(Mesh, TEXT("luvBakeTestMaterials"), false);
	if (TestTrue(TEXT("baked: ") + R.Error, R.Mesh != nullptr) && TestEqual(TEXT("two slots"), R.Mesh->GetStaticMaterials().Num(), 2))
	{
		TestEqual(TEXT("one instance made"), R.Materials.Num(), 1);
		UMaterialInstanceConstant* Made = Cast<UMaterialInstanceConstant>(R.Mesh->GetStaticMaterials()[0].MaterialInterface);
		if (TestNotNull(TEXT("slot 0 is a constant instance"), Made))
		{
			TestFalse(TEXT("savable"), Made->HasAnyFlags(RF_Transient));
			TestTrue(TEXT("next to the mesh"), Made->GetPathName().StartsWith(TEXT("/Game/LiveUnrealViewport/Baked/luvBakeTestMaterials_Slot0")));
			TestTrue(TEXT("parent is the test material"), Made->Parent && Made->Parent->GetName() == TEXT("M_LuvTestParams"));
			float V = 0.0f;
			TestTrue(TEXT("Rough kept"), Made->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Rough")), V, true) &&
				FMath::IsNearlyEqual(V, 0.3f));
			bool bOn = false;
			FGuid Guid;
			TestTrue(TEXT("switch kept"), Made->GetStaticSwitchParameterValue(FHashedMaterialParameterInfo(TEXT("UseTint")), bOn, Guid) && bOn);
		}
		TestTrue(TEXT("slot 1 refers to its material"), R.Mesh->GetStaticMaterials()[1].MaterialInterface == Red);
	}

	if (R.Actor.IsValid())
	{
		InWorld->DestroyActor(R.Actor.Get());
	}
	for (UMaterialInstanceConstant* Asset : R.Materials)
	{
		Asset->ClearFlags(RF_Public | RF_Standalone);
		Asset->MarkAsGarbage();
	}
	if (R.Mesh)
	{
		R.Mesh->ClearFlags(RF_Public | RF_Standalone);
		R.Mesh->MarkAsGarbage();
	}
	Slots.Clear();
	InWorld->DestroyActor(Owner);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvBakeEmptyTest, "LiveUnrealViewport.Bake.NothingToBake", LUV_TEST_FLAGS)
bool FLuvBakeEmptyTest::RunTest(const FString& Parameters)
{
	FLuvBakeResult R = LuvBake::Bake(nullptr, TEXT("nothing"), false);
	TestNull(TEXT("no mesh"), R.Mesh);
	TestFalse(TEXT("error message"), R.Error.IsEmpty());
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS
