#include "LuvDepthViewExtension.h"

#include "DataDrivenShaderPlatformInfo.h"
#include "GlobalShader.h"
#include "RHIGPUReadback.h"
#include "RenderGraphUtils.h"
#include "SceneRenderTargetParameters.h"
#include "SceneView.h"
#include "ShaderParameterStruct.h"

namespace
{
class FLuvLinearDepthCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FLuvLinearDepthCS);
	SHADER_USE_PARAMETER_STRUCT(FLuvLinearDepthCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, SceneDepth)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, OutDepth)
		SHADER_PARAMETER(FVector4f, InvDeviceZToWorldZ)
		SHADER_PARAMETER(FIntPoint, OutSize)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

IMPLEMENT_GLOBAL_SHADER(FLuvLinearDepthCS, "/Plugin/LiveUnrealViewport/Private/LuvLinearDepth.usf", "MainCS", SF_Compute);
}  // namespace

void FLuvDepthViewExtension::SetTarget_RenderThread(FRHIGPUTextureReadback* Readback, FIntPoint Size)
{
	check(IsInRenderingThread());
	PendingReadback = Readback;
	PendingTexture = nullptr;
	PendingSize = Size;
}

void FLuvDepthViewExtension::SetTextureTarget_RenderThread(FRHITexture* Texture, FIntPoint Size)
{
	check(IsInRenderingThread());
	PendingReadback = nullptr;
	PendingTexture = Texture;
	PendingSize = Size;
}

void FLuvDepthViewExtension::PostRenderBasePassDeferred_RenderThread(FRDGBuilder& GraphBuilder, FSceneView& InView,
	const FRenderTargetBindingSlots& RenderTargets, TRDGUniformBufferRef<FSceneTextureUniformParameters> SceneTextures)
{
	if ((!PendingReadback && !PendingTexture) || PendingSize.X <= 0 || PendingSize.Y <= 0)
	{
		return;
	}
	FRDGTextureRef SceneDepth = SceneTextures->GetParameters()->SceneDepthTexture;
	if (!SceneDepth)
	{
		return;
	}

	FRDGTextureRef Linear = GraphBuilder.CreateTexture(
		FRDGTextureDesc::Create2D(PendingSize, PF_R32_FLOAT, FClearValueBinding::None, TexCreate_UAV | TexCreate_ShaderResource),
		TEXT("LuvLinearDepth"));

	FLuvLinearDepthCS::FParameters* Parameters = GraphBuilder.AllocParameters<FLuvLinearDepthCS::FParameters>();
	Parameters->SceneDepth = SceneDepth;
	Parameters->OutDepth = GraphBuilder.CreateUAV(Linear);
	Parameters->InvDeviceZToWorldZ = InView.InvDeviceZToWorldZTransform;
	Parameters->View = InView.ViewUniformBuffer;  // the view's rectangle in SceneDepth (internal resolution)
	Parameters->OutSize = PendingSize;

	TShaderMapRef<FLuvLinearDepthCS> Shader(GetGlobalShaderMap(InView.GetFeatureLevel()));
	FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("LuvLinearDepth"), Shader, Parameters,
		FComputeShaderUtils::GetGroupCount(PendingSize, 8));
	if (PendingReadback)
	{
		AddEnqueueCopyPass(GraphBuilder, PendingReadback, Linear);
	}
	else
	{
		FRDGTextureRef Target = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(PendingTexture, TEXT("LuvSharedDepth")));
		AddCopyTexturePass(GraphBuilder, Linear, Target);
	}

	PendingReadback = nullptr;
	PendingTexture = nullptr;
}
