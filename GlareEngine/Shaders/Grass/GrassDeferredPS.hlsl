#include "GrassCommon.hlsli"

struct GrassPSIn
{
    float4 PosH           : SV_POSITION;
    float3 PosW           : POSITION0;
    float3 NormalW        : NORMAL;
    float3 TerrainNormalW : NORMAL1;
    float3 TangentW       : TANGENT;
    float2 BladeUV        : TEXCOORD0; // x = side [-1..1], y = height t [0..1]
    float4 BladeAttrs     : TEXCOORD1; // x = AO, y = Dryness, z = ClumpHash, w = GustIntensity
    float3 CurPosition    : TEXCOORD2;
    float3 PrePosition    : TEXCOORD3;
    float  DistToEye      : TEXCOORD4;
};

// Shading Model ID encoded in GBUFFER_MSR.a (128/255 = Foliage SSS, 255/255 = Standard PBR)
static const float kFoliageShadingModel = 128.0f / 255.0f;

float3 ComputeGrassAlbedo(GrassPSIn pin, out float outDryness)
{
    float side = pin.BladeUV.x;
    float t = saturate(pin.BladeUV.y);
    float dryness = pin.BladeAttrs.y;
    float clumpHash = pin.BladeAttrs.z;
    float gust = pin.BladeAttrs.w;
    outDryness = dryness;

    // Debug visualizations
    if (gDebugVisMode == 1)
    {
        // LOD debug: LOD0=Green, LOD1=Yellow, LOD2=Red
        if (gDrawLODLevel == 0u) return float3(0.15f, 0.85f, 0.25f);
        if (gDrawLODLevel == 1u) return float3(0.95f, 0.80f, 0.12f);
        return float3(0.95f, 0.22f, 0.18f);
    }
    if (gDebugVisMode == 2)
    {
        // Voronoi clump ID visualization
        return saturate(float3(
            frac(clumpHash * 3.17f),
            frac(clumpHash * 7.43f + 0.33f),
            frac(clumpHash * 11.91f + 0.67f)));
    }
    if (gDebugVisMode == 3)
    {
        // Wind gust wave visualization
        return lerp(float3(0.05f, 0.18f, 0.45f), float3(1.0f, 0.85f, 0.20f), saturate(gust));
    }

    // Organic root-to-tip chlorophyll gradient
    float gradT = pow(t, 0.82f);
    float3 healthyColor = lerp(gBaseColor, gTipColor, gradT);

    // Subtle clump-level hue/brightness richness
    float clumpLuma = lerp(0.84f, 1.18f, clumpHash);
    healthyColor *= float3(lerp(0.92f, 1.08f, clumpHash), clumpLuma, lerp(1.05f, 0.90f, clumpHash));

    // Sun-bleached dry tips & meadow patches
    float tipDryMask = saturate(dryness * (0.45f + 0.75f * t));
    float3 bladeColor = lerp(healthyColor, gDryColor * lerp(0.65f, 1.12f, t), tipDryMask);

    // Subtle botanical midrib vein + fibrous longitudinal stripe micro-detail
    float midrib = 1.0f - 0.10f * exp(-abs(side) * 7.0f);
    bladeColor *= midrib;

    // Seamless root & far-distance blend with underlying ProceduralTerrain grass albedo
    if (gTerrainGrassAlbedoSRV >= 0 && gTerrainColorBlend > 0.001f)
    {
        float2 terrainUV = pin.PosW.xz / max(gTerrainSyncParams0.y, 1.0f);
        float3 terrainAlbedo = gSRVMap[NonUniformResourceIndex(gTerrainGrassAlbedoSRV)].Sample(gSamplerAnisoWrap, terrainUV).rgb;
        float rootFactor = (1.0f - smoothstep(0.0f, 0.35f, t)) * 0.72f;
        float farFactor = smoothstep(gFarNormalBlendStart, gMaxRenderDist, pin.DistToEye) * 0.60f;
        float blendW = saturate(max(rootFactor, farFactor) * gTerrainColorBlend);
        bladeColor = lerp(bladeColor, terrainAlbedo * 1.05f, blendW);
    }

    return bladeColor;
}

void main(
    GrassPSIn pin,
    bool isFrontFace : SV_IsFrontFace,
    out float3 GBUFFER_Emissive     : SV_Target0,
    out float4 GBUFFER_Normal       : SV_Target1,
    out float4 GBUFFER_MSR          : SV_Target2,
    out float4 GBUFFER_BaseColor    : SV_Target3,
    out float4 GBUFFER_WorldTangent : SV_Target4,
    out float2 GBUFFER_MotionVector : SV_Target5)
{
    float t = saturate(pin.BladeUV.y);
    float clumpAO = pin.BladeAttrs.x;
    float gust = pin.BladeAttrs.w;

    float dryness = 0.0f;
    float3 albedo = ComputeGrassAlbedo(pin, dryness);

    // Flip normal on back-facing side so two-sided blades shade properly, then blend toward terrain normal at distance
    float3 N = normalize(pin.NormalW);
    if (!isFrontFace)
    {
        N = -N;
    }
    // Keep normal biased upward so backfaces never turn pitch black
    float3 terrainN = normalize(pin.TerrainNormalW);
    float farNormalT = smoothstep(gFarNormalBlendStart, gMaxRenderDist, pin.DistToEye);
    N = normalize(lerp(N, terrainN, saturate(farNormalT * 0.75f + (1.0f - smoothstep(0.0f, 0.28f, t)) * 0.45f)));

    // Root-to-tip vertical micro-AO * clump AO
    float verticalAO = lerp(gTipAO, 1.0f, smoothstep(0.0f, 0.65f, t));
    float finalAO = saturate(verticalAO * clumpAO);

    // Waxy cuticle roughness (slightly glossier along wind-bent upper blade crests)
    float roughness = saturate(gRoughness - 0.08f * t - 0.05f * gust * t);

    // Thin blade translucency increases toward tip
    float translucency = saturate(gSubsurfaceStrength * (0.28f + 0.72f * t) * (1.0f - 0.25f * dryness));

    float3 T = normalize(pin.TangentW);

    GBUFFER_Emissive     = float3(0.0f, 0.0f, 0.0f);
    GBUFFER_Normal       = float4(N * 0.5f + 0.5f, t);
    GBUFFER_MSR          = float4(0.0f, translucency, roughness, kFoliageShadingModel);
    GBUFFER_BaseColor    = float4(saturate(albedo), finalAO);
    GBUFFER_WorldTangent = float4(T * 0.5f + 0.5f, saturate(dryness));

    // Exact per-pixel TAA / FSR / DLSS motion vector (with jitter cancellation matching terrain/meshes)
    float2 cancelJitter = gPreJitterOffset - gCurJitterOffset;
    GBUFFER_MotionVector = (((pin.PrePosition.xy / pin.PrePosition.z) - (pin.CurPosition.xy / pin.CurPosition.z)) - cancelJitter) * float2(0.5f, -0.5f);
}
