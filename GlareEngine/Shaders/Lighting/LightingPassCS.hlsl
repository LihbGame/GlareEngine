#include "../Shadow/RealTimeShadowHelper.hlsli"

Texture2D<float3> GBUFFER_Emissive      : register(t0);
Texture2D<float4> GBUFFER_Normal        : register(t1);
Texture2D<float4> GBUFFER_MSR           : register(t2);
Texture2D<float4> GBUFFER_BaseColor     : register(t3);
Texture2D<float4> GBUFFER_WorldTangent  : register(t4);
Texture2D<float>  DepthTexture          : register(t5);

RWTexture2D<float3> OutColor            : register(u0);

static const uint SHADING_MODEL_FOLIAGE     = 128u;
static const uint SHADING_MODEL_DEFAULT_LIT = 255u;

float3 ComputeFoliageDirectionalLighting(
    in SurfaceProperties Surface,
    float3 tangentW,
    float translucency,
    float bladeHeightT,
    float dryness)
{
    float3 result = float3(0.0f, 0.0f, 0.0f);
    if (gDirectionalLightsCount <= 0 || !gEnableDirectionalLight)
    {
        return result;
    }

    float3 N = Surface.N;
    float3 V = Surface.V;
    float3 T = normalize(tangentW);
    float roughness = max(Surface.roughness, 0.08f);
    // Slight longitudinal normal shift along blade axis mimics waxy grass cuticle highlights
    float3 specN = normalize(lerp(N, normalize(N - T * 0.14f), 0.55f));
    float specNdotV = saturate(dot(specN, V));

    float3 sssColor = lerp(
        Surface.c_diff * float3(1.18f, 1.38f, 0.45f),
        float3(0.88f, 0.94f, 0.30f),
        saturate(dryness) * 0.45f);

    float shadowSmooth = smoothstep(0.0f, 1.0f, Surface.ShadowFactor);
    float primaryShadow = lerp(1.0f, shadowSmooth, gShadowIntensity);

    for (int i = 0; i < gDirectionalLightsCount; ++i)
    {
        float3 L = normalize(-gLights[i].Direction);
        float lightShadow = (i == 0) ? primaryShadow : 1.0f;
        float3 radiance = gLights[i].Strength * lightShadow;

        // 1. Soft wrap diffuse for multi-scattering through dense blades
        float wrapNdotL = saturate((dot(N, L) + 0.35f) / 1.35f);
        float3 diffuse = (Surface.c_diff / PI) * wrapNdotL;

        // 2. Cuticle microfacet GGX specular + subtle grazing sheen
        float3 H = normalize(L + V);
        float specNdotL = saturate(dot(specN, L));
        float NDF = DistributionGGX(specN, H, roughness);
        float G = GeometrySmith(specN, V, L, roughness);
        float3 F = fresnelSchlick(saturate(dot(H, V)), float3(0.035f, 0.035f, 0.035f));
        float3 specular = (NDF * G * F) / (4.0f * specNdotV * specNdotL + 0.001f) * specNdotL;

        // 3. SIGGRAPH backlit subsurface translucency (thin-leaf forward scatter)
        float3 H_sss = normalize(L + N * 0.45f);
        float VdotH_sss = pow(saturate(dot(V, -H_sss)), 4.0f);
        float backScatter = (VdotH_sss * 0.85f + saturate(dot(-N, L)) * 0.25f) * translucency;
        float3 sss = sssColor * backScatter * (0.30f + 0.70f * bladeHeightT);

        result += (diffuse + specular * Surface.ao + sss) * radiance;
    }

    return result;
}

[numthreads(8, 8, 1)]
void main( uint3 DTid : SV_DispatchThreadID )
{
    uint2 pixelPos = DTid.xy;
    uint shadingModel = (uint)round(GBUFFER_MSR[pixelPos].a * 255.0f);

    if (shadingModel == SHADING_MODEL_DEFAULT_LIT)
    {
        float3 normal = GBUFFER_Normal[pixelPos].xyz * 2.0f - 1.0f;
        float3 emissive = GBUFFER_Emissive[pixelPos].xyz;
        float3 metallicSpecRoughness = GBUFFER_MSR[pixelPos].xyz;
        float4 baseColorAndAO = GBUFFER_BaseColor[pixelPos];
        // Match the jittered depth sample at the pixel center in the terrain profile.
        float2 samplePos = float2(pixelPos) + (gTerrainCSMEnabled != 0 ? 0.5f : 0.0f);
        float3 worldPos = Reconstruct_Position(samplePos * gInvRenderTargetSize, DepthTexture[pixelPos], gInvViewProj);

        SurfaceProperties Surface;
        Surface.N = normalize(normal);
        Surface.V = normalize(gEyePosW - worldPos);
        Surface.worldPos = worldPos;
        Surface.NdotV = saturate(dot(Surface.N, Surface.V));
        Surface.c_diff = baseColorAndAO.rgb * (1 - metallicSpecRoughness.x);
        Surface.c_spec = lerp(DielectricSpecular, baseColorAndAO.rgb, metallicSpecRoughness.x);
        Surface.roughness = metallicSpecRoughness.z;
        Surface.alpha = metallicSpecRoughness.z * metallicSpecRoughness.z;
        Surface.alphaSqr = Surface.alpha * Surface.alpha;
        Surface.ao = baseColorAndAO.a;

        // Begin accumulating light starting with emissive
        float3 color = emissive;

        //Lighting and Shadow
        Surface.ShadowFactor = CalcCascadedShadowFactor(worldPos);
        if (gCSMDebugMode != 0)
        {
            OutColor[pixelPos] = CSMDebugColor(worldPos, Surface.ShadowFactor);
            return;
        }
        color += ComputeLighting(gLights, Surface);

        //SSAO
        float ssao = gSsaoTex[pixelPos];

        Surface.ao = min(Surface.ao, ssao);

        if (gIsRenderTiledBaseLighting)
        {
            if (!gIsClusterBaseLighting)
            {
                //Shading each light using Tiled Base
                color += ComputeTiledLighting(pixelPos, Surface);
            }
            else
            {
                //Shading each light using Cluster Base
                float viewZ = (1.0 / (gZMagic * DepthTexture[pixelPos] + 1.0)) * gFarZ;
                color += ComputeClusterLighting(pixelPos, viewZ, Surface);
            }
        }

        if (gIsIndoorScene)
        {
            //Indoor environment light(local environment light)
            color += baseColorAndAO.rgb * gAmbientLight.rgb * Surface.ao;
        }
        else
        {
            Surface.c_diff *= Surface.ao;
            Surface.c_spec *= Surface.ao;
            //Outdoor environment light (IBL)
            color += IBL_Diffuse(Surface);
            color += IBL_Specular(Surface);
        }

        OutColor[pixelPos] = color;
    }
    else if (shadingModel == SHADING_MODEL_FOLIAGE)
    {
        float4 normalAndHeight = GBUFFER_Normal[pixelPos];
        float3 normal = normalAndHeight.xyz * 2.0f - 1.0f;
        float bladeHeightT = normalAndHeight.a;
        float3 emissive = GBUFFER_Emissive[pixelPos].xyz;
        float3 msr = GBUFFER_MSR[pixelPos].xyz;
        float translucency = msr.y;
        float roughness = msr.z;
        float4 baseColorAndAO = GBUFFER_BaseColor[pixelPos];
        float4 tangentAndDry = GBUFFER_WorldTangent[pixelPos];
        float3 tangentW = tangentAndDry.xyz * 2.0f - 1.0f;
        float dryness = tangentAndDry.a;

        float2 samplePos = float2(pixelPos) + (gTerrainCSMEnabled != 0 ? 0.5f : 0.0f);
        float3 worldPos = Reconstruct_Position(samplePos * gInvRenderTargetSize, DepthTexture[pixelPos], gInvViewProj);

        SurfaceProperties Surface;
        Surface.N = normalize(normal);
        Surface.V = normalize(gEyePosW - worldPos);
        Surface.worldPos = worldPos;
        Surface.NdotV = saturate(dot(Surface.N, Surface.V));
        Surface.c_diff = baseColorAndAO.rgb;
        Surface.c_spec = float3(0.035f, 0.035f, 0.035f);
        Surface.roughness = roughness;
        Surface.alpha = roughness * roughness;
        Surface.alphaSqr = Surface.alpha * Surface.alpha;

        float ssao = gSsaoTex[pixelPos];
        Surface.ao = min(baseColorAndAO.a, lerp(1.0f, ssao, 0.55f));
        Surface.ShadowFactor = CalcCascadedShadowFactor(worldPos);
        if (gCSMDebugMode != 0)
        {
            OutColor[pixelPos] = CSMDebugColor(worldPos, Surface.ShadowFactor);
            return;
        }

        float3 color = emissive;
        color += ComputeFoliageDirectionalLighting(Surface, tangentW, translucency, bladeHeightT, dryness);

        if (gIsRenderTiledBaseLighting)
        {
            if (!gIsClusterBaseLighting)
            {
                color += ComputeTiledLighting(pixelPos, Surface);
            }
            else
            {
                float viewZ = (1.0 / (gZMagic * DepthTexture[pixelPos] + 1.0)) * gFarZ;
                color += ComputeClusterLighting(pixelPos, viewZ, Surface);
            }
        }

        if (gIsIndoorScene)
        {
            // Sky-ground hemisphere indirect bounce for shadowed & grazing grass blades
            float hemi = Surface.N.y * 0.5f + 0.5f;
            float3 skyBounce = float3(0.14f, 0.21f, 0.30f);
            float3 groundBounce = float3(0.06f, 0.08f, 0.04f);
            float3 hemiAmbient = lerp(groundBounce, skyBounce, hemi) * (0.45f + 0.55f * bladeHeightT);
            color += Surface.c_diff * (gAmbientLight.rgb + hemiAmbient * gAmbientLight.w) * Surface.ao;
        }
        else
        {
            Surface.c_diff *= Surface.ao;
            Surface.c_spec *= Surface.ao;
            color += IBL_Diffuse(Surface);
            color += IBL_Specular(Surface);
        }

        OutColor[pixelPos] = color;
    }
}
