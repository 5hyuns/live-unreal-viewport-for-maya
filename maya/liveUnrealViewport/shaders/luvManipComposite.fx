// luvManipComposite.fx (DirectX 11) - copies manipulator pixels from the
// offscreen manipulator pass into the viewport, except where UE geometry is
// nearer than the manipulator.

float4x4 gWVPXf : WorldViewProjection;

Texture2D gManipColor;  // manipulator pass color
Texture2D gManipDepth;  // manipulator pass device depth, 1 where nothing was drawn
Texture2D gUeDepthTex;  // R32F, UE linear view depth in cm, +inf where empty

bool gTestUeDepth = false;
float4 gProjZ;          // as in luvComposite.fx
float2 gDepthRemap;

struct VsIn
{
    float3 Pos : POSITION;
    float2 UV : TEXCOORD0;
};

struct VsOut
{
    float4 HPos : SV_Position;
    float2 UV : TEXCOORD0;
};

VsOut VS_Luv(VsIn In)
{
    VsOut Out;
    Out.HPos = mul(float4(In.Pos, 1.0f), gWVPXf);
    Out.UV = In.UV;
    return Out;
}

float4 PS_Luv(VsOut In) : SV_Target
{
    uint w, h, ueW, ueH;
    gManipColor.GetDimensions(w, h);
    int2 texel = int2(min(In.UV * float2(w, h), float2(w, h) - 1.0f));
    float manipZ = gManipDepth.Load(int3(texel, 0)).r;
    if (manipZ >= 1.0f)
        discard;  // no manipulator here

    if (gTestUeDepth)
    {
        gUeDepthTex.GetDimensions(ueW, ueH);
        int2 ueTexel = int2(min(In.UV * float2(ueW, ueH), float2(ueW, ueH) - 1.0f));
        float d = gUeDepthTex.Load(int3(ueTexel, 0)).r;
        if (d < 1.0e30f)
        {
            float clipZ = -d * gProjZ.x + gProjZ.y;
            float clipW = -d * gProjZ.z + gProjZ.w;
            float ueZ = saturate((clipZ / clipW) * gDepthRemap.x + gDepthRemap.y);
            if (ueZ < manipZ)
                discard;  // UE geometry in front
        }
    }
    float4 c = gManipColor.Load(int3(texel, 0));
    return float4(c.rgb, 1.0f);
}

technique10 Main
{
    pass p0
    {
        SetVertexShader(CompileShader(vs_5_0, VS_Luv()));
        SetGeometryShader(NULL);
        SetPixelShader(CompileShader(ps_5_0, PS_Luv()));
    }
}
