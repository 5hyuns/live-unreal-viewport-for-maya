#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "ShaderCore.h"

class FLiveUnrealViewportRuntimeModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		// Global shaders need their directory mapped before shaders load,
		// which is why this module loads at PostConfigInit.
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("LiveUnrealViewport"));
		if (Plugin.IsValid())
		{
			AddShaderSourceDirectoryMapping(TEXT("/Plugin/LiveUnrealViewport"),
				FPaths::Combine(Plugin->GetBaseDir(), TEXT("Shaders")));
		}
	}
};

IMPLEMENT_MODULE(FLiveUnrealViewportRuntimeModule, LiveUnrealViewportRuntime)
