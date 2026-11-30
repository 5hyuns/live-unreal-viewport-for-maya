// Adds one pass right before post processing that writes linear view depth
// (cm) to an R32F texture and queues it for CPU readback, or copies it into a
// given texture (the shared GPU path). At that point the depth holds opaque
// and masked surfaces and the translucent ones whose material has "Output
// Depth and Velocity" on (where their opacity passes the material's opacity
// mask clip value); other translucent surfaces leave no depth.
//
// The extension is never gathered for editor viewports. The frame renderer
// adds it to its own view family only.
#pragma once

#include "CoreMinimal.h"
#include "SceneViewExtension.h"

class FRHIGPUTextureReadback;
class FRHITexture;

class LIVEUNREALVIEWPORTRUNTIME_API FLuvDepthViewExtension : public FSceneViewExtensionBase
{
public:
	explicit FLuvDepthViewExtension(const FAutoRegister& AutoRegister) : FSceneViewExtensionBase(AutoRegister) {}

	// Render thread: where the next frame's depth goes, a readback or an
	// R32F texture of the given size. Cleared after use.
	void SetTarget_RenderThread(FRHIGPUTextureReadback* Readback, FIntPoint Size);
	void SetTextureTarget_RenderThread(FRHITexture* Texture, FIntPoint Size);
	bool HasTarget_RenderThread() const { return PendingReadback != nullptr || PendingTexture != nullptr; }

	virtual void SetupViewFamily(FSceneViewFamily& InViewFamily) override {}
	virtual void SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView) override {}
	virtual void BeginRenderViewFamily(FSceneViewFamily& InViewFamily) override {}
	virtual void PrePostProcessPass_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& InView, const FPostProcessingInputs& Inputs) override;

protected:
	virtual bool IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const override { return false; }

private:
	FRHIGPUTextureReadback* PendingReadback = nullptr;
	FRHITexture* PendingTexture = nullptr;
	FIntPoint PendingSize = FIntPoint::ZeroValue;
};
