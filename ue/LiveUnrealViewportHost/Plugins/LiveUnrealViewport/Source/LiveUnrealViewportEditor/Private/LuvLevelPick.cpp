#include "LuvLevelPick.h"

#include "CanvasTypes.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "EngineModule.h"
#include "EngineUtils.h"
#include "HitProxies.h"
#include "LegacyScreenPercentageDriver.h"
#include "RHI.h"
#include "RenderingThread.h"
#include "SceneView.h"
#include "UnrealClient.h"

namespace
{
// A render target the hit proxies are drawn into, read back on the CPU.
class FHitProxyTarget : public FRenderTarget, public FHitProxyConsumer
{
public:
	explicit FHitProxyTarget(FIntPoint InSize) : Size(InSize) {}

	void Init()
	{
		const FIntPoint TargetSize = Size;
		FTextureRHIRef* Out = &RenderTargetTextureRHI;
		ENQUEUE_RENDER_COMMAND(LuvCreateHitProxyTarget)([TargetSize, Out](FRHICommandListImmediate& RHICmdList)
		{
			const FRHITextureCreateDesc Desc = FRHITextureCreateDesc::Create2D(TEXT("LuvHitProxyTexture"))
				.SetExtent(TargetSize)
				.SetFormat(PF_B8G8R8A8)
				.SetFlags(ETextureCreateFlags::RenderTargetable | ETextureCreateFlags::ShaderResource)
				.SetClearValue(FClearValueBinding::White)
				.SetInitialState(ERHIAccess::SRVMask);
			*Out = RHICreateTexture(Desc);
			// White means "no hit proxy".
			RHICmdList.Transition(FRHITransitionInfo(Out->GetReference(), ERHIAccess::Unknown, ERHIAccess::RTV));
			FRHIRenderPassInfo Pass(Out->GetReference(), ERenderTargetActions::Clear_Store);
			RHICmdList.BeginRenderPass(Pass, TEXT("LuvClearHitProxies"));
			RHICmdList.EndRenderPass();
		});
	}

	virtual FIntPoint GetSizeXY() const override { return Size; }
	FTextureRHIRef& Texture() { return RenderTargetTextureRHI; }
	virtual void AddHitProxy(HHitProxy* HitProxy) override { HitProxies.Add(HitProxy); }

	FIntPoint Size;
	TArray<TRefCountPtr<HHitProxy>> HitProxies;
};

bool IsUnder(const AActor* Actor, const AActor* Root)
{
	for (const AActor* A = Actor; A; A = A->GetAttachParentActor())
	{
		if (A == Root)
		{
			return true;
		}
	}
	return false;
}

// Where the ray meets the component: its own geometry when it can be traced,
// otherwise its bounds (the near side of the box), otherwise its centre.
FVector HitPoint(const UPrimitiveComponent* Component, const AActor* Actor, const FVector& Origin, const FVector& Direction)
{
	const FVector End = Origin + Direction * 1.0e7;
	if (Component)
	{
		FHitResult Hit;
		FCollisionQueryParams Params(NAME_None, true);
		if (const_cast<UPrimitiveComponent*>(Component)->LineTraceComponent(Hit, Origin, End, Params))
		{
			return Hit.ImpactPoint;
		}
	}
	const FBox Box = Component ? Component->Bounds.GetBox() : Actor->GetComponentsBoundingBox(true);
	FVector Point;
	FVector Normal;
	float Time = 0.0f;
	if (Box.IsValid && FMath::LineExtentBoxIntersection(Box, Origin, End, FVector::ZeroVector, Point, Normal, Time))
	{
		return Point;
	}
	return Box.IsValid ? Box.GetCenter() : Actor->GetActorLocation();
}
}  // namespace

bool LuvLevelPick::ParseRect(const FString& Text, uint32 Width, uint32 Height, FIntRect& Rect, bool& bSingle)
{
	TArray<FString> Parts;
	Text.ParseIntoArrayWS(Parts);
	if (Parts.Num() != 5 || Width == 0 || Height == 0)
	{
		return false;
	}
	double V[4];
	for (int32 I = 0; I < 4; ++I)
	{
		V[I] = FMath::Clamp(FCString::Atod(*Parts[I]), 0.0, 1.0);
	}
	const int32 X0 = FMath::Clamp(int32(FMath::FloorToDouble(FMath::Min(V[0], V[2]) * Width)), 0, int32(Width) - 1);
	const int32 Y0 = FMath::Clamp(int32(FMath::FloorToDouble(FMath::Min(V[1], V[3]) * Height)), 0, int32(Height) - 1);
	const int32 X1 = FMath::Clamp(int32(FMath::CeilToDouble(FMath::Max(V[0], V[2]) * Width)), X0 + 1, int32(Width));
	const int32 Y1 = FMath::Clamp(int32(FMath::CeilToDouble(FMath::Max(V[1], V[3]) * Height)), Y0 + 1, int32(Height));
	Rect = FIntRect(X0, Y0, X1, Y1);
	bSingle = Parts[4] == TEXT("1");
	return true;
}

TArray<FLuvPickHit> LuvLevelPick::Pick(UWorld* World, const FLuvViewRequest& Request, const FIntRect& Rect, bool bSingle,
	const AActor* Root)
{
	TArray<FLuvPickHit> Hits;
	if (!World || !World->Scene || Request.Width == 0 || Request.Height == 0 || Rect.Area() <= 0)
	{
		return Hits;
	}
	const FIntPoint Size(int32(Request.Width), int32(Request.Height));
	const LuvCoords::FCameraPose Pose = LuvCoords::CameraToUE(Request.CameraWorld, Request.Up);
	const FMatrix Projection = LuvCoords::ProjectionToUE(Request.Projection, Request.bOrtho, Request.NearClip, Request.FarClip);

	FHitProxyTarget Target(Size);
	Target.Init();
	FlushRenderingCommands();  // the view family reads the target's texture

	// The game show flags of Maya's image, so what can be clicked is what is seen.
	FEngineShowFlags ShowFlags(ESFIM_Game);
	ApplyViewMode(VMI_Lit, true, ShowFlags);
	ShowFlags.SetHitProxies(true);
	FMatrix InvViewProjection;
	{
		FSceneViewFamilyContext Family(FSceneViewFamily::ConstructionValues(&Target, World->Scene, ShowFlags)
										   .SetTime(World->GetTime())
										   .SetRealtimeUpdate(true));
		Family.SetScreenPercentageInterface(new FLegacyScreenPercentageDriver(Family, 1.0f));
		FSceneViewInitOptions Options;
		Options.ViewFamily = &Family;
		Options.SetViewRectangle(FIntRect(FIntPoint::ZeroValue, Size));
		Options.ViewOrigin = Pose.Location;
		Options.ViewRotationMatrix = LuvCoords::ViewRotationMatrixForPose(Pose);
		Options.ProjectionMatrix = Projection;
		Options.BackgroundColor = FLinearColor::White;
		Options.FOV = Options.DesiredFOV = Request.bOrtho ? 90.0f : LuvCoords::HorizontalFovDegrees(Request.Projection);
		FSceneView* View = new FSceneView(Options);
		Family.Views.Add(View);
		View->StartFinalPostprocessSettings(Pose.Location);
		View->EndFinalPostprocessSettings(Options);
		InvViewProjection = View->ViewMatrices.GetInvViewProjectionMatrix();

		FCanvas Canvas(&Target, &Target, World, World->GetFeatureLevel(), FCanvas::CDM_DeferDrawing, 1.0f);
		GetRendererModule().BeginRenderingViewFamily(&Canvas, &Family);
		Canvas.Flush_GameThread();
	}

	TArray<FColor> Pixels;
	{
		FTextureRHIRef* Texture = &Target.Texture();
		TArray<FColor>* Out = &Pixels;
		const FIntRect ReadRect = Rect;
		ENQUEUE_RENDER_COMMAND(LuvReadHitProxies)([Texture, Out, ReadRect](FRHICommandListImmediate& RHICmdList)
		{
			RHICmdList.ReadSurfaceData(Texture->GetReference(), ReadRect, *Out, FReadSurfaceDataFlags());
		});
		FlushRenderingCommands();
	}
	const int32 RectWidth = Rect.Width();
	if (Pixels.Num() != RectWidth * Rect.Height())
	{
		return Hits;
	}

	// Pixels in the order they are looked at: from the centre outwards for a
	// single click (the first actor found wins), row by row otherwise.
	TArray<FIntPoint> Order;
	Order.Reserve(Pixels.Num());
	for (int32 Y = 0; Y < Rect.Height(); ++Y)
	{
		for (int32 X = 0; X < RectWidth; ++X)
		{
			Order.Emplace(X, Y);
		}
	}
	if (bSingle)
	{
		const FVector2D Centre((RectWidth - 1) * 0.5, (Rect.Height() - 1) * 0.5);
		Order.StableSort([&Centre](const FIntPoint& A, const FIntPoint& B)
		{
			return FVector2D::DistSquared(FVector2D(A), Centre) < FVector2D::DistSquared(FVector2D(B), Centre);
		});
	}
	TSet<const AActor*> Seen;
	for (const FIntPoint& At : Order)
	{
		const FColor Color = Pixels[At.Y * RectWidth + At.X];
		if (Color == FColor::White)
		{
			continue;
		}
		HHitProxy* Proxy = GetHitProxyById(FHitProxyId(Color));
		HActor* ActorProxy = Proxy && Proxy->IsA(HActor::StaticGetType()) ? static_cast<HActor*>(Proxy) : nullptr;
		AActor* Actor = ActorProxy ? ActorProxy->Actor : nullptr;
		if (!IsValid(Actor) || IsUnder(Actor, Root) || Actor->HasAnyFlags(RF_Transient))
		{
			if (bSingle && Proxy)
			{
				break;  // something else is in front at the click: no level actor
			}
			continue;
		}
		if (Seen.Contains(Actor))
		{
			continue;
		}
		Seen.Add(Actor);
		const FVector2D Screen(Rect.Min.X + At.X + 0.5, Rect.Min.Y + At.Y + 0.5);
		FVector Origin;
		FVector Direction;
		FSceneView::DeprojectScreenToWorld(Screen, FIntRect(FIntPoint::ZeroValue, Size), InvViewProjection, Origin, Direction);
		FLuvPickHit& Hit = Hits.AddDefaulted_GetRef();
		Hit.Actor = Actor;
		Hit.Hit = HitPoint(ActorProxy->PrimComponent, Actor, Origin, Direction);
		if (bSingle)
		{
			break;
		}
	}
	// The texture goes with the render thread's last use of it.
	FTextureRHIRef Texture = Target.Texture();
	ENQUEUE_RENDER_COMMAND(LuvReleaseHitProxyTarget)([Texture](FRHICommandListImmediate&) mutable { Texture.SafeRelease(); });
	Target.Texture().SafeRelease();
	return Hits;
}
