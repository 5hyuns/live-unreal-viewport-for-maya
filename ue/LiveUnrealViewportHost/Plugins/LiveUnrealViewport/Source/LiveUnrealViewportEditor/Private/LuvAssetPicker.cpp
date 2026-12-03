#include "LuvAssetPicker.h"

#include "AssetRegistry/AssetData.h"
#include "ContentBrowserModule.h"
#include "Framework/Application/SlateApplication.h"
#include "GenericPlatform/GenericWindow.h"
#include "IContentBrowserSingleton.h"
#include "LuvLog.h"
#include "LuvProtocolInclude.h"
#include "LuvSession.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CoreMisc.h"
#include "Modules/ModuleManager.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "LuvAssetPicker"

bool LuvAssetKindFromName(const FString& Name, ELuvAssetKind& OutKind)
{
	using namespace luv::protocol;
	const FTCHARToUTF8 Utf8(*Name);
	const std::string_view Word(Utf8.Get(), Utf8.Length());
	if (Word == kAssetKindLevel) OutKind = ELuvAssetKind::Level;
	else if (Word == kAssetKindTexture) OutKind = ELuvAssetKind::Texture;
	else if (Word == kAssetKindEngineActor) OutKind = ELuvAssetKind::EngineActor;
	else if (Word == kAssetKindMaterial) OutKind = ELuvAssetKind::MayaMaterial;
	else return false;
	return true;
}

namespace
{
// The asset classes the picker lists for a kind (subclasses too).
TArray<FTopLevelAssetPath> ClassesOf(ELuvAssetKind Kind)
{
	switch (Kind)
	{
	case ELuvAssetKind::Level:
		return {FTopLevelAssetPath(TEXT("/Script/Engine"), TEXT("World"))};
	case ELuvAssetKind::Texture:
		return {FTopLevelAssetPath(TEXT("/Script/Engine"), TEXT("Texture"))};
	case ELuvAssetKind::EngineActor:
		return {FTopLevelAssetPath(TEXT("/Script/Engine"), TEXT("StaticMesh")),
			FTopLevelAssetPath(TEXT("/Script/Engine"), TEXT("SkeletalMesh")),
			FTopLevelAssetPath(TEXT("/Script/Niagara"), TEXT("NiagaraSystem")),
			FTopLevelAssetPath(TEXT("/Script/Engine"), TEXT("Blueprint"))};
	default:
		return {UMaterialInterface::StaticClass()->GetClassPathName()};
	}
}

FText KindLabel(ELuvAssetKind Kind)
{
	switch (Kind)
	{
	case ELuvAssetKind::Level: return LOCTEXT("Level", "a UE level");
	case ELuvAssetKind::Texture: return LOCTEXT("Texture", "a UE texture");
	case ELuvAssetKind::EngineActor: return LOCTEXT("EngineActor", "an Engine Actor asset");
	default: return LOCTEXT("Material", "a UE material");
	}
}
}  // namespace

FLuvAssetPicker::FLuvAssetPicker(bool bInAllowWindow) : bAllowWindow(bInAllowWindow)
{
}

FLuvAssetPicker::~FLuvAssetPicker()
{
	Close();
}

void FLuvAssetPicker::Open(uint64 InTargetId, ELuvAssetKind InKind)
{
	TargetId = InTargetId;
	if (bOpen && InKind != CurrentKind)
	{
		Close();  // the window lists one kind of asset
	}
	CurrentKind = InKind;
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

void FLuvAssetPicker::Close()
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

void FLuvAssetPicker::Pick(const FString& ObjectPath)
{
	if (!bOpen || ObjectPath.IsEmpty())
	{
		return;
	}
	Picks.Add({CurrentKind, TargetId, ObjectPath});
	UE_LOG(LogLiveUnrealViewport, Log, TEXT("Picked for Maya (%s, %llu): %s"), *KindLabel(CurrentKind).ToString(), TargetId,
		*ObjectPath);
	Close();
}

TArray<FLuvAssetPick> FLuvAssetPicker::TakePicks()
{
	return MoveTemp(Picks);
}

void FLuvAssetPicker::OnAssetChosen(const FAssetData& Asset)
{
	if (Asset.IsValid())
	{
		Pick(Asset.GetObjectPathString());
	}
}

void FLuvAssetPicker::OnWindowClosed(const TSharedRef<SWindow>&)
{
	// Closed by the user: no pick.
	Window.Reset();
	GetSelection.Unbind();
	bOpen = false;
}

void FLuvAssetPicker::UpdateTitle()
{
	if (Window.IsValid())
	{
		Window->SetTitle(FText::Format(LOCTEXT("Title", "Pick {0} for {1}"), KindLabel(CurrentKind), FText::FromString(LuvClientName())));
	}
}

void FLuvAssetPicker::OpenWindow()
{
	if (!bAllowWindow || !FSlateApplication::IsInitialized() || IsRunningCommandlet())
	{
		return;
	}

	FAssetPickerConfig Config;
	Config.Filter.ClassPaths = ClassesOf(CurrentKind);
	Config.Filter.bRecursiveClasses = true;
	Config.SelectionMode = ESelectionMode::Single;
	Config.InitialAssetViewType = EAssetViewType::Tile;
	Config.bFocusSearchBoxWhenOpened = true;
	Config.bAllowNullSelection = false;
	Config.bAllowDragging = false;
	// Engine and plugin assets too (BasicShapeMaterial and the like).
	Config.bForceShowEngineContent = true;
	Config.bForceShowPluginContent = true;
	Config.SaveSettingsName = TEXT("LuvAssetPicker");
	Config.OnAssetDoubleClicked = FOnAssetDoubleClicked::CreateRaw(this, &FLuvAssetPicker::OnAssetChosen);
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
	Window->SetOnWindowClosed(FOnWindowClosed::CreateRaw(this, &FLuvAssetPicker::OnWindowClosed));
	FSlateApplication::Get().AddWindow(Window.ToSharedRef());
	Window->BringToFront(true);
	if (TSharedPtr<FGenericWindow> Native = Window->GetNativeWindow())
	{
		Native->HACK_ForceToFront();
	}
}

#undef LOCTEXT_NAMESPACE
