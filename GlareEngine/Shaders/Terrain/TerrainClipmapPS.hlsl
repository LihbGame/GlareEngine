#include "TerrainCommon.hlsli"
#include "../Shadow/RealTimeShadowHelper.hlsli"

struct PBRParams
{
    float3  Albedo;
    float3  Normal;
    float   Roughness;
    float   Metallic;
    float   AO;
};

PBRParams BlendMaterialLayers(float4 weights, float2 tiledUV, float2 tiledUvDx, float2 tiledUvDy, float2 worldXZ)
{
    PBRParams result = (PBRParams)0;
    float w[5];
    w[0] = weights.r; // grass
    w[1] = weights.g; // lightdirt
    w[2] = weights.b; // darkdirt
    w[3] = weights.a; // stone
    w[4] = max(0, 1.0 - w[0] - w[1] - w[2] - w[3]); // snow
    float layerSampleThreshold = 0.0001;

    // Skip only negligible layers to preserve soft mask transitions.
    [unroll]
    for (int i = 0; i < TERRAIN_NUM_LAYERS; i++)
    {
        if (w[i] < layerSampleThreshold) continue;

        float3 albedo = SampleStableStochastic(gTerrainLayerAlbedo[i].x, tiledUV, tiledUvDx, tiledUvDy);
        float3 normalSample = SampleStableStochastic(gTerrainLayerNormal[i].x, tiledUV, tiledUvDx, tiledUvDy);
        float roughness = SampleStableStochasticScalar(gTerrainLayerRoughness[i].x, tiledUV, tiledUvDx, tiledUvDy) * gTerrainRoughnessScale;
        float metallic = SampleStableStochasticScalar(gTerrainLayerMetallic[i].x, tiledUV, tiledUvDx, tiledUvDy) * gTerrainMetallicScale;
        float ao = SampleStableStochasticScalar(gTerrainLayerAO[i].x, tiledUV, tiledUvDx, tiledUvDy);

        result.Albedo += albedo * w[i];
        result.Normal += normalSample * w[i];
        result.Roughness += roughness * w[i];
        result.Metallic += metallic * w[i];
        result.AO += ao * w[i];
    }

    return result;
}

float4 main(ClipmapDomainOut pin) : SV_TARGET
{
    float2 tiledUV = pin.WorldXZ / gTerrainTexScale;
    float2 tiledUvDx = ddx(tiledUV);
    float2 tiledUvDy = ddy(tiledUV);

    // Compute TBN for normal map decoding
    float3 N = normalize(pin.NormalW);
    float3 T = normalize(pin.TangentW);
    T = normalize(T - dot(T, N) * N);
    float3 B = normalize(cross(T, N));
    float3x3 TBN = float3x3(T, B, N);

    PBRParams mat = BlendMaterialLayers(pin.MatWeights, tiledUV, tiledUvDx, tiledUvDy, pin.WorldXZ);

    float3 normalT = normalize(2.0 * mat.Normal - 1.0);
    float3 bumpedNormalW = normalize(mul(normalT, TBN));
    float wetFilm = 0.0;
    ApplyTerrainShoreWetness(mat.Albedo, bumpedNormalW, mat.Roughness, pin.PosW, N, pin.MatWeights, wetFilm);

    float shadow = CalcCascadedShadowFactor(pin.PosW);
    if (gCSMDebugMode != 0)
        return float4(CSMDebugColor(pin.PosW, shadow), 1.0f);
    float3 lit = mat.Albedo * mat.AO * gAmbientLight.rgb;
    if (gDirectionalLightsCount > 0 && gEnableDirectionalLight)
    {
        float3 lightDir = normalize(-gLights[0].Direction);
        float3 viewDir = normalize(gTerrainEyePosW - pin.PosW);
        float wetSpec = wetFilm * 0.22 * pow(saturate(dot(reflect(-viewDir, bumpedNormalW), lightDir)), 32.0);
        float3 radiance = gLights[0].Strength * lerp(1.0f, shadow, gShadowIntensity);
        lit += (mat.Albedo + wetSpec) * saturate(dot(bumpedNormalW, lightDir)) * radiance / PI;
    }

    return float4(lit, 1.0);
}
