using System.IO;
using UnrealBuildTool;

public class LiveUnrealViewportRuntime : ModuleRules
{
	public LiveUnrealViewportRuntime(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;

		// LuvProtocol.h / LuvIpc.h are shared with the Maya plugin and live at
		// <repo>/shared/protocol, used from there in the repository. A packaged
		// plugin carries a copy in Source/ThirdParty/LuvShared, put there by
		// tools/package-ue.ps1 in its staging copy of the plugin.
		string Packaged = Path.Combine(PluginDirectory, "Source", "ThirdParty", "LuvShared");
		string RepoRoot = Path.GetFullPath(Path.Combine(PluginDirectory, "..", "..", "..", ".."));
		PublicIncludePaths.Add(Directory.Exists(Packaged) ? Packaged : Path.Combine(RepoRoot, "shared", "protocol"));

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "GeometryCache", "PhysicsCore", "RenderCore", "Renderer", "RHI" });
		PrivateDependencyModuleNames.AddRange(new string[] { "Projects" });
	}
}
