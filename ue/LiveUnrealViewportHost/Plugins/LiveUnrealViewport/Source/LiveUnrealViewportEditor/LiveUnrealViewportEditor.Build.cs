using UnrealBuildTool;

public class LiveUnrealViewportEditor : ModuleRules
{
	public LiveUnrealViewportEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"ApplicationCore",
			"Core",
			"CoreUObject",
			"Engine",
			"ImageCore",
			"RenderCore",
			"Renderer",
			"RHI",
			"UnrealEd",
			"Slate",
			"SlateCore",
			"WorkspaceMenuStructure",
			"LiveUnrealViewportRuntime",
			"LevelSequenceEditor",
			"MovieScene",
			"ContentBrowser",
			"Niagara",
			"MeshDescription",
			"StaticMeshDescription",
			"AssetRegistry",
			"AlembicLibrary",
			"GeometryCache",
		});

		// Shared GPU textures for Maya (D3D12 only).
		if (Target.Platform.IsInGroup(UnrealPlatformGroup.Windows))
		{
			PrivateDependencyModuleNames.Add("D3D12RHI");
			AddEngineThirdPartyPrivateStaticDependencies(Target, "DX12");
		}
	}
}
