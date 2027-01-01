#include "GrassCommon.hlsli"
#include "../Shadow/RealTimeShadowHelper.hlsli"

struct GrassPSIn
{
    float4 PosH           : SV_POSITION;
    float3 PosW           : POSITION0;
    float3 NormalW        : NORMAL;
    float3 TerrainNormalW : NORMAL1;
    float3 TangentW       : TANGENT;
    float2 BladeUV        : TEXCOORD0;
    float4 BladeAttrs     : TEXCOORD1;
    float3 CurPosition    : TEXCOORD2;
    float3 PrePosition    : TEXCOORD3;
    float  DistToEye      : TEXCOORD4;
};

float4 main(GrassPSIn pin, bool isFrontFace : SV_IsFrontFace) : SV_TARGET
{
    float side = pin.BladeUV.x;
    float t = saturate(pin.BladeUV.y);
    float clumpAO = pin.BladeAttrs.x;
    float dryness = pin.BladeAttrs.y;
    float clumpHash = pin.BladeAttrs.z;
    float gust = pin.BladeAttrs.w;

    float3 albedo;
    if (gDebugVisMode == 1)
    {
        albedo = (gDrawLODLevel == 0u) ? float3(0.15f, 0.85f, 0.25f)
               : ((gDrawLODLevel == 1u) ? float3(0.95f, 0.80f, 0.12f) : float3(0.95f, 0.22f, 0.18f));
    }
    else if (gDebugVisMode == 2)
    {
        albedo = saturate(float3(frac(clumpHash * 3.17f), frac(clumpHash * 7.43f + 0.33f), frac(clumpHash * 11.91f + 0.67f)));
    }
    else if (gDebugVisMode == 3)
    {
        albedo = lerp(float3(0.05f, 0.18f, 0.45f), float3(1.0f, 0.85f, 0.20f), saturate(gust));
    }
    else
    {
        float3 healthy = lerp(gBaseColor, gTipColor, pow(t, 0.82f));
        healthy *= float3(lerp(0.92f, 1.08f, clumpHash), lerp(0.84f, 1.18f, clumpHash), lerp(1.05f, 0.90f, clumpHash));
        albedo = lerp(healthy, gDryColor * lerp(0.65f, 1.12f, t), saturate(dryness * (0.45f + 0.75f * t)));
        albedo *= (1.0f - 0.10f * exp(-abs(side) * 7.0f));

        if (gTerrainGrassAlbedoSRV >= 0 && gTerrainColorBlend > 0.001f)
        {
            float2 terrainUV = pin.PosW.xz / max(gTerrainSyncParams0.y, 1.0f);
            float3 terrainAlbedo = gSRVMap[NonUniformResourceIndex(gTerrainGrassAlbedoSRV)].Sample(gSamplerAnisoWrap, terrainUV).rgb;
            float rootFactor = (1.0f - smoothstep(0.0f, 0.35f, t)) * 0.72f;
            float farFactor = smoothstep(gFarNormalBlendStart, gMaxRenderDist, pin.DistToEye) * 0.60f;
            albedo = lerp(albedo, terrainAlbedo * 1.05f, saturate(max(rootFactor, farFactor) * gTerrainColorBlend));
        }
    }

    float3 N = normalize(pin.NormalW);
    if (!isFrontFace)
    {
        N = -N;
    }
    float3 terrainN = normalize(pin.TerrainNormalW);
    float farNormalT = smoothstep(gFarNormalBlendStart, gMaxRenderDist, pin.DistToEye);
    N = normalize(lerp(N, terrainN, saturate(farNormalT * 0.75f + (1.0f - smoothstep(0.0f, 0.28f, t)) * 0.45f)));

    float3 V = normalize(gEyePosW - pin.PosW);
    float3 T = normalize(pin.TangentW);
    float verticalAO = lerp(gTipAO, 1.0f, smoothstep(0.0f, 0.65f, t));
    float ao = saturate(verticalAO * clumpAO);
    float roughness = saturate(gRoughness - 0.08f * t - 0.05f * gust * t);
    float translucency = saturate(gSubsurfaceStrength * (0.28f + 0.72f * t) * (1.0f - 0.25f * dryness));

    float shadow = CalcCascadedShadowFactor(pin.PosW);
    if (gCSMDebugMode != 0)
    {
        return float4(CSMDebugColor(pin.PosW, shadow), 1.0f);
    }

    float3 color = float3(0.0f, 0.0f, 0.0f);
    if (gDirectionalLightsCount > 0 && gEnableDirectionalLight)
    {
        for (int i = 0; i < gDirectionalLightsCount; ++i)
        {
            float lightShadow = (i == 0) ? lerp(1.0f, smoothstep(0.0f, 1.0f, shadow), gShadowIntensity) : 1.0f;
            float3 L = normalize(-gLights[i].Direction);
            float3 radiance = gLights[i].Strength * lightShadow;

            // Soft wrap diffuse
            float wrapNdotL = saturate((dot(N, L) + 0.35f) / 1.35f);
            float3 diffuse = (albedo / PI) * wrapNdotL;

            // Waxy cuticle specular
            float3 H = normalize(L + V);
            float NdotL = saturate(dot(N, L));
            float NdotV = saturate(dot(N, V));
            float NDF = DistributionGGX(N, H, max(roughness, 0.08f));
            float G = GeometrySmith(N, V, L, max(roughness, 0.08f));
            float3 F = fresnelSchlick(saturate(dot(H, V)), float3(0.035f, 0.035f, 0.035f));
            float3 specular = (NDF * G * F) / (4.0f * NdotV * NdotL + 0.001f) * NdotL;

            // Backlit subsurface translucency
            float3 H_sss = normalize(L + N * 0.45f);
            float VdotH_sss = pow(saturate(dot(V, -H_sss)), 4.0f);
            float backScatter = (VdotH_sss * 0.85f + saturate(dot(-N, L)) * 0.25f) * translucency;
            float3 sssColor = lerp(albedo * float3(1.15f, 1.35f, 0.45f), float3(0.88f, 0.94f, 0.30f), dryness * 0.45f);

            color += (diffuse + specular * ao + sssColor * backScatter) * radiance;
        }
    }

    // Sky-ground hemisphere ambient bounce
    float hemi = N.y * 0.5f + 0.5f;
    float3 skyBounce = float3(0.14f, 0.21f, 0.30f);
    float3 groundBounce = float3(0.06f, 0.08f, 0.04f);
    float3 ambient = albedo * lerp(groundBounce, skyBounce, hemi) * ao * (0.45f + 0.55f * t);

    color += ambient * gAmbientLight.w;
    return float4(color, 1.0f);
}
