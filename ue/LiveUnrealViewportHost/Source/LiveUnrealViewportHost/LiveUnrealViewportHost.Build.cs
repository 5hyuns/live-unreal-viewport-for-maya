using UnrealBuildTool;

public class LiveUnrealViewportHost : ModuleRules
{
	public LiveUnrealViewportHost(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine" });
	}
}
