// luvComposite.fx (DirectX 11) - draws the UE image into the Maya viewport.
// Color is copied as is (see gUseLut); linear depth (cm) becomes Maya device depth, so
// Maya objects drawn afterwards are hidden behind UE geometry.

float4x4 gWVPXf : WorldViewProjection;

Texture2D gColorTex;   // BGRA8, display-encoded
Texture2D gDepthTex;   // R32F, linear view depth in cm, +inf where empty

float2 gImageSize;     // texels
float4 gProjZ;         // Maya projection column for z: (P22, P32, P23, P33)
float2 gDepthRemap;    // window depth = ndc z * x + y
bool gFlipV = false;
// Pushes UE depth away from the camera before it becomes device depth:
// x times the largest depth step to a neighbouring texel (the surface slope
// per texel) plus y times the depth, at most 2 % of the depth. 0 for the UE
// image itself; the selection pass uses it so a wireframe on a streamed
// surface stays in front of UE's depth of that surface, which moves by a
// fraction of a texel from frame to frame (temporal anti-aliasing).
float2 gDepthPush = float2(0.0f, 0.0f);

float PushedDepth(int2 texel, float d)
{
    if (gDepthPush.x == 0.0f && gDepthPush.y == 0.0f) return d;
    int2 last = int2(gImageSize) - 1;
    float slope = 0.0f;
    int2 offsets[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
    for (int i = 0; i < 4; ++i)
    {
        float n = gDepthTex.Load(int3(clamp(texel + offsets[i], int2(0, 0), last), 0)).r;
        if (n < 1.0e30f) slope = max(slope, abs(n - d));
    }
    return d + min(gDepthPush.x * slope + gDepthPush.y * d, 0.02f * d);
}

// Inverse of Maya's view transform, sampled on a gLutSize^3 grid and laid out
// as gLutSize slices side by side (blue picks the slice, red runs across it,
// green down it). Used only when color-managed viewing is on.
Texture2D gLutTex;
float gLutSize = 33.0f;
bool gUseLut = false;

float3 LutTexel(int3 i)
{
    int n = int(gLutSize);
    return gLutTex.Load(int3(i.z * n + i.x, i.y, 0)).rgb;
}

float3 ApplyLut(float3 c)
{
    float3 p = saturate(c) * (gLutSize - 1.0f);
    int3 i0 = int3(floor(p));
    int3 i1 = min(i0 + 1, int(gLutSize) - 1);
    float3 f = p - float3(i0);
    float3 c00 = lerp(LutTexel(int3(i0.x, i0.y, i0.z)), LutTexel(int3(i1.x, i0.y, i0.z)), f.x);
    float3 c10 = lerp(LutTexel(int3(i0.x, i1.y, i0.z)), LutTexel(int3(i1.x, i1.y, i0.z)), f.x);
    float3 c01 = lerp(LutTexel(int3(i0.x, i0.y, i1.z)), LutTexel(int3(i1.x, i0.y, i1.z)), f.x);
    float3 c11 = lerp(LutTexel(int3(i0.x, i1.y, i1.z)), LutTexel(int3(i1.x, i1.y, i1.z)), f.x);
    return lerp(lerp(c00, c10, f.y), lerp(c01, c11, f.y), f.z);
}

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

struct PsOut
{
    float4 Color : SV_Target;
    float Depth : SV_Depth;
};

VsOut VS_Luv(VsIn In)
{
    VsOut Out;
    Out.HPos = mul(float4(In.Pos, 1.0f), gWVPXf);
    Out.UV = gFlipV ? float2(In.UV.x, 1.0f - In.UV.y) : In.UV;
    return Out;
}

PsOut PS_Luv(VsOut In)
{
    int2 texel = int2(clamp(In.UV * gImageSize, float2(0.0f, 0.0f), gImageSize - 1.0f));
    float4 color = gColorTex.Load(int3(texel, 0));
    float d = gDepthTex.Load(int3(texel, 0)).r;

    float windowZ = 1.0f;  // far plane where UE drew nothing
    if (d < 1.0e30f)
    {
        d = PushedDepth(texel, d);
        // View-space point (0, 0, -d): Maya cameras look down -Z.
        float clipZ = -d * gProjZ.x + gProjZ.y;
        float clipW = -d * gProjZ.z + gProjZ.w;
        windowZ = saturate((clipZ / clipW) * gDepthRemap.x + gDepthRemap.y);
    }

    PsOut Out;
    Out.Color = float4(gUseLut ? ApplyLut(color.rgb) : color.rgb, 1.0f);
    Out.Depth = windowZ;
    return Out;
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
