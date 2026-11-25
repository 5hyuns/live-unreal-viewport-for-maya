#include "LuvMaterialPicker.h"

#include "AssetRegistry/AssetData.h"
#include "ContentBrowserModule.h"
#include "Framework/Application/SlateApplication.h"
#include "GenericPlatform/GenericWindow.h"
#include "IContentBrowserSingleton.h"
#include "LuvLog.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CoreMisc.h"
#include "Modules/ModuleManager.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "LuvMaterialPicker"

FLuvMaterialPicker::FLuvMaterialPicker(bool bInAllowWindow) : bAllowWindow(bInAllowWindow)
{
}

FLuvMaterialPicker::~FLuvMaterialPicker()
{
	Close();
}

void FLuvMaterialPicker::Open(uint64 InSlotId)
{
	SlotId = InSlotId;
	if (bOpen)
	{
		UpdateTitle();
		if (Window.IsValid())
		{
			Window->BringToFront(true);
			if (TSharedPtr<FGenericWindow> Native = Window->GetNativeWindow())
			{
				Native->HACK_ForceToFront();
			}
		}
		return;
	}
	bOpen = true;
	OpenWindow();
}

void FLuvMaterialPicker::Close()
{
	bOpen = false;
	if (Window.IsValid())
	{
		const TSharedRef<SWindow> ToClose = Window.ToSharedRef();
		Window.Reset();
		ToClose->SetOnWindowClosed(FOnWindowClosed());
		ToClose->RequestDestroyWindow();
	}
	GetSelection.Unbind();
}

void FLuvMaterialPicker::Pick(const FString& ObjectPath)
{
	if (!bOpen || ObjectPath.IsEmpty())
	{
		return;
	}
	Picks.Add({SlotId, ObjectPath});
	UE_LOG(LogLiveUnrealViewport, Log, TEXT("Material picked for slot %llu: %s"), SlotId, *ObjectPath);
	Close();
}

TArray<FLuvMaterialPick> FLuvMaterialPicker::TakePicks()
{
	return MoveTemp(Picks);
}

void FLuvMaterialPicker::OnAssetChosen(const FAssetData& Asset)
{
	if (Asset.IsValid())
	{
		Pick(Asset.GetObjectPathString());
	}
}

void FLuvMaterialPicker::OnWindowClosed(const TSharedRef<SWindow>&)
{
	// Closed by the user: no pick.
	Window.Reset();
	GetSelection.Unbind();
	bOpen = false;
}

void FLuvMaterialPicker::UpdateTitle()
{
	if (Window.IsValid())
	{
		Window->SetTitle(FText::Format(LOCTEXT("Title", "Pick a UE material for Maya (slot {0})"),
			FText::AsNumber(SlotId, &FNumberFormattingOptions::DefaultNoGrouping())));
	}
}

void FLuvMaterialPicker::OpenWindow()
{
	if (!bAllowWindow || !FSlateApplication::IsInitialized() || IsRunningCommandlet())
	{
		return;
	}

	FAssetPickerConfig Config;
	Config.Filter.ClassPaths.Add(UMaterialInterface::StaticClass()->GetClassPathName());
	Config.Filter.bRecursiveClasses = true;
	Config.SelectionMode = ESelectionMode::Single;
	Config.InitialAssetViewType = EAssetViewType::Tile;
	Config.bFocusSearchBoxWhenOpened = true;
	Config.bAllowNullSelection = false;
	Config.bAllowDragging = false;
	// Engine and plugin materials too (BasicShapeMaterial and the like).
	Config.bForceShowEngineContent = true;
	Config.bForceShowPluginContent = true;
	Config.SaveSettingsName = TEXT("LuvMaterialPicker");
	Config.OnAssetDoubleClicked = FOnAssetDoubleClicked::CreateRaw(this, &FLuvMaterialPicker::OnAssetChosen);
	Config.OnAssetEnterPressed = FOnAssetEnterPressed::CreateLambda([this](const TArray<FAssetData>& Selected)
	{
		if (Selected.Num() > 0)
		{
			OnAssetChosen(Selected[0]);
		}
	});
	Config.GetCurrentSelectionDelegates.Add(&GetSelection);

	FContentBrowserModule& ContentBrowser = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser");
	const TSharedRef<SWidget> AssetPicker = ContentBrowser.Get().CreateAssetPicker(Config);

	// Topmost, so it shows over Maya even when Windows does not let the
	// editor take the foreground.
	Window = SNew(SWindow)
		.ClientSize(FVector2D(720, 560))
		.SupportsMaximize(false)
		.SupportsMinimize(false)
		.IsTopmostWindow(true)
		.SizingRule(ESizingRule::UserSized)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.FillHeight(1.0f)
			.Padding(4.0f)
			[
				AssetPicker
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.HAlign(HAlign_Right)
			.Padding(4.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(2.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("Use", "Use"))
					.IsEnabled_Lambda([this]()
					{
						return GetSelection.IsBound() && GetSelection.Execute().Num() > 0;
					})
					.OnClicked_Lambda([this]()
					{
						if (GetSelection.IsBound())
						{
							const TArray<FAssetData> Selected = GetSelection.Execute();
							if (Selected.Num() > 0)
							{
								OnAssetChosen(Selected[0]);
							}
						}
						return FReply::Handled();
					})
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(2.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("Cancel", "Cancel"))
					.OnClicked_Lambda([this]()
					{
						Close();
						return FReply::Handled();
					})
				]
			]
		];
	UpdateTitle();
	Window->SetOnWindowClosed(FOnWindowClosed::CreateRaw(this, &FLuvMaterialPicker::OnWindowClosed));
	FSlateApplication::Get().AddWindow(Window.ToSharedRef());
	Window->BringToFront(true);
	if (TSharedPtr<FGenericWindow> Native = Window->GetNativeWindow())
	{
		Native->HACK_ForceToFront();
	}
}

#undef LOCTEXT_NAMESPACE
