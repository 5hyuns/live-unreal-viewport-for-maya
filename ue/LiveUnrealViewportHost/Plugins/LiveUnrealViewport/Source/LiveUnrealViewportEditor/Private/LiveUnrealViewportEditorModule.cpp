#include "Editor.h"
#include "Framework/Docking/TabManager.h"
#include "LuvIpcInclude.h"
#include "LuvLog.h"
#include "LuvSession.h"
#include "Modules/ModuleManager.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "WorkspaceMenuStructure.h"
#include "WorkspaceMenuStructureModule.h"

DEFINE_LOG_CATEGORY(LogLiveUnrealViewport);

#define LOCTEXT_NAMESPACE "LiveUnrealViewport"

namespace
{
const FName StatusTabId(TEXT("LiveUnrealViewportStatus"));
}

class FLiveUnrealViewportEditorModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		UE_LOG(LogLiveUnrealViewport, Log, TEXT("Live Unreal Viewport loaded (protocol %u.%u)"),
			unsigned(luv::protocol::kVersionMajor), unsigned(luv::protocol::kVersionMinor));

		Session = MakeUnique<FLuvSession>();
		Session->Start();
		// Closing the editor: the session ends while the editor world and
		// Slate are still up (module shutdown comes after both are gone).
		ShutdownHandle = FEditorDelegates::OnShutdownPostPackagesSaved.AddRaw(this, &FLiveUnrealViewportEditorModule::StopSession);

		FGlobalTabmanager::Get()
			->RegisterNomadTabSpawner(StatusTabId,
				FOnSpawnTab::CreateRaw(this, &FLiveUnrealViewportEditorModule::SpawnStatusTab))
			.SetDisplayName(LOCTEXT("TabTitle", "Live Unreal Viewport"))
			.SetTooltipText(LOCTEXT("TabTooltip", "Connection to Maya or another client application, and frame timings."))
			.SetGroup(WorkspaceMenu::GetMenuStructure().GetToolsCategory());
	}

	virtual void ShutdownModule() override
	{
		FEditorDelegates::OnShutdownPostPackagesSaved.Remove(ShutdownHandle);
		if (FSlateApplication::IsInitialized())
		{
			FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(StatusTabId);
		}
		StopSession();
	}

private:
	void StopSession()
	{
		if (Session)
		{
			Session->Stop();
			Session.Reset();
		}
	}

	TSharedRef<SDockTab> SpawnStatusTab(const FSpawnTabArgs& Args)
	{
		return SNew(SDockTab)
			.TabRole(ETabRole::NomadTab)
			[
				SNew(SBorder)
				.Padding(8.0f)
				[
					SNew(STextBlock)
					.Text_Raw(this, &FLiveUnrealViewportEditorModule::GetStatusText)
				]
			];
	}

	FText GetStatusText() const
	{
		if (!Session || !Session->GetStatus().bStarted)
		{
			return LOCTEXT("NotStarted",
				"Session not started; see the Output Log.");
		}
		const FLuvSessionStatus& S = Session->GetStatus();
		FString Text = S.bConnected
			? FString::Printf(TEXT("Connected to %s (pid %u)\n"), *S.ClientName, S.MayaPid)
			: FString(TEXT("Waiting for a client (Maya, Blender)\n"));
		Text += FString::Printf(TEXT("This editor: process id %u\n"), unsigned(luv::ipc::currentPid()));
		Text += FString::Printf(TEXT("Requests handled: %llu (last seq %llu)\n"),
			(unsigned long long)S.RequestsHandled, (unsigned long long)S.LastSeq);
		Text += FString::Printf(TEXT("Image: %u x %u\n"), S.Width, S.Height);
		Text += FString::Printf(TEXT("Client nodes: %d\n"), S.NodeCount);
		Text += FString::Printf(TEXT("Apply: %.2f ms   Render: %.2f ms\n"), S.LastApplyMs, S.LastRenderMs);
		if (S.bThrottleOverrideActive)
		{
			Text += FString::Printf(TEXT("Background throttling is off while %s is connected.\n"), *S.ClientName);
		}
		if (S.WorldAdvanceMode != 0)
		{
			Text += FString::Printf(TEXT("World kept advancing (mode %d, luv.WorldAdvance).\n"), S.WorldAdvanceMode);
		}
		return FText::FromString(Text);
	}

	TUniquePtr<FLuvSession> Session;
	FDelegateHandle ShutdownHandle;
};

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FLiveUnrealViewportEditorModule, LiveUnrealViewportEditor)
