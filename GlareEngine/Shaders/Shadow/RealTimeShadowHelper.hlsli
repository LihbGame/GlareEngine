#include "../Misc/PBRLighting.hlsli"

uint SelectCSMCascade(float viewDepth)
{
    uint cascadeIndex = 0;

    if (gCSMCascadeCount > 1 && viewDepth > gCSMCascadeSplits.x)
    {
        cascadeIndex = 1;
    }
    if (gCSMCascadeCount > 2 && viewDepth > gCSMCascadeSplits.y)
    {
        cascadeIndex = 2;
    }
    if (gCSMCascadeCount > 3 && viewDepth > gCSMCascadeSplits.z)
    {
        cascadeIndex = 3;
    }

    return min(cascadeIndex, (uint)max(gCSMCascadeCount - 1, 0));
}

float SampleCSMShadowMap(uint cascadeIndex, float3 worldPos, out bool valid)
{
    float4 shadowPosH = mul(float4(worldPos, 1.0f), gCSMShadowTransform[cascadeIndex]);
    float3 shadowCoord = shadowPosH.xyz / shadowPosH.w;
    valid = all(shadowCoord >= 0.0f) && all(shadowCoord <= 1.0f);
    if (!valid)
    {
        return 1.0f;
    }

    int shadowMapIndex = gCSMShadowMapIndex[cascadeIndex];
    uint width, height, numMips;
    gSRVMap[NonUniformResourceIndex(shadowMapIndex)].GetDimensions(0, width, height, numMips);

    float2 texelSize = 1.0f / float2(width, height);
    float percentLit = 0.0f;
    // Four bilinear comparisons keep the filter footprint tight on steep terrain.
    [branch]
    if (gTerrainCSMEnabled != 0)
    {
        const float2 taps[4] = {
            float2(-0.5f, -0.5f), float2(0.5f, -0.5f),
            float2(-0.5f,  0.5f), float2(0.5f,  0.5f)
        };
        [unroll]
        for (int tap = 0; tap < 4; ++tap)
        {
            percentLit += gSRVMap[NonUniformResourceIndex(shadowMapIndex)].SampleCmpLevelZero(
                gSamplerShadow, shadowCoord.xy + taps[tap] * texelSize, shadowCoord.z).r;
        }
        return percentLit * 0.25f;
    }

    const float2 offsets[9] =
    {
        float2(-1.0f, -1.0f), float2(0.0f, -1.0f), float2(1.0f, -1.0f),
        float2(-1.0f,  0.0f), float2(0.0f,  0.0f), float2(1.0f,  0.0f),
        float2(-1.0f,  1.0f), float2(0.0f,  1.0f), float2(1.0f,  1.0f)
    };

    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        percentLit += gSRVMap[NonUniformResourceIndex(shadowMapIndex)].SampleCmpLevelZero(
            gSamplerShadow, shadowCoord.xy + offsets[i] * texelSize, shadowCoord.z).r;
    }

    return saturate(percentLit / 9.0f);
}

float CascadeBlendWeight(uint cascadeIndex, float viewDepth)
{
    if (gCSMBlendFraction <= 0.0f || cascadeIndex + 1 >= (uint)gCSMCascadeCount)
        return 0.0f;

    float start = max(gNearZ, 0.1f);
    if (cascadeIndex > 0)
        start = gCSMCascadeSplits[cascadeIndex - 1];
    float end = gCSMCascadeSplits[cascadeIndex];
    return smoothstep(end - (end - start) * gCSMBlendFraction, end, viewDepth);
}

float CalcCascadedShadowFactor(float3 worldPos)
{
    float viewDepth = mul(float4(worldPos, 1.0f), gView).z;
    uint cascadeIndex = SelectCSMCascade(viewDepth);
    bool valid;
    float visibility = SampleCSMShadowMap(cascadeIndex, worldPos, valid);
    float weight = CascadeBlendWeight(cascadeIndex, viewDepth);
    [branch]
    if (weight > 0.0f)
    {
        bool nextValid;
        float nextVisibility = SampleCSMShadowMap(cascadeIndex + 1, worldPos, nextValid);
        if (nextValid)
            return valid ? lerp(visibility, nextVisibility, weight) : nextVisibility;
    }
    return visibility;
}

float3 CSMDebugColor(float3 worldPos, float visibility)
{
    if (gCSMDebugMode == 2)
        return visibility.xxx;

    const float3 colors[4] = {
        float3(0.12, 0.8, 0.25), float3(0.1, 0.45, 1.0),
        float3(1.0, 0.6, 0.05), float3(0.95, 0.15, 0.25)
    };
    float viewDepth = mul(float4(worldPos, 1.0f), gView).z;
    uint index = SelectCSMCascade(viewDepth);
    return lerp(colors[index], colors[min(index + 1, 3u)], CascadeBlendWeight(index, viewDepth));
}

//---------------------------------------------------------------------------------------
// PCF for shadow mapping.
//---------------------------------------------------------------------------------------

//PCF box filter
float CalcShadowFactor(float4 shadowPosH)
{
    // Complete projection by doing division by w.
    shadowPosH.xyz /= shadowPosH.w;

    // Depth in NDC space.
    float depth = shadowPosH.z;

    uint width, height, numMips;
    gSRVMap[gShadowMapIndex].GetDimensions(0, width, height, numMips);

    // Texel size.
    float dx = 1.0f / (float)width;

    float percentLit = 0.0f;
    const float2 offsets[9] =
    {
        float2(-dx, -dx), float2(0.0f, -dx), float2(dx, -dx),
        float2(-dx, 0.0f), float2(0.0f, 0.0f), float2(dx, 0.0f),
        float2(-dx, +dx), float2(0.0f, +dx), float2(dx, +dx)
    };

    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        percentLit += gSRVMap[gShadowMapIndex].SampleCmpLevelZero(gSamplerShadow,
            shadowPosH.xy + offsets[i], depth).r;
    }
    percentLit /= 9.0f;
    return clamp(percentLit, 0.0f, 1.0f);
}

float PCF(float4 shadowPosH)
{
    // Complete projection by doing division by w.
    shadowPosH.xyz /= shadowPosH.w;
    // Depth in NDC space.
    float depth = shadowPosH.z;

    uint width, height, numMips;
    gSRVMap[gShadowMapIndex].GetDimensions(0, width, height, numMips);

    // Texel size.
    float dx = 1.0f / (float)width;


    float  visibility = 0.0;

    float  filterSize = dx;
    //caculate poisson disk samples
    DiskSamples poissonDisk = poissonDiskSamples(shadowPosH.xy);

    [unroll]
    for (int i = 0; i < NUM_SAMPLES; i++)
    {
        float2  texcoords = poissonDisk.Samples[i] * filterSize + shadowPosH.xy;
        visibility += gSRVMap[gShadowMapIndex].SampleCmpLevelZero(gSamplerShadow,
            texcoords, depth).r;
    }

    return visibility / float(NUM_SAMPLES);
}

//Calculation of average depth of occluders
float findBlocker(Texture2D shadowMap, DiskSamples diskSamples, float texelSize, float2 uv, float zReceiver)
{
    float totalDepth = 0.0;
    int blockCount = 0;

    for (int i = 0; i < NUM_SAMPLES; i++) {
        float2 simpleUV = uv + diskSamples.Samples[i] * texelSize*10;
        float shadowMapDepth = shadowMap.Sample(gSamplerLinearClamp, simpleUV).r;
        if (zReceiver > (shadowMapDepth + 0.00001f)) {
            totalDepth += shadowMapDepth;
            blockCount += 1;
        }
    }
    //No Occlusion
    if (blockCount == 0) {
        return -1.0;
    }
    //Fully Occlusion
    if (blockCount == NUM_SAMPLES) {
        return 2.0;
    }
    return totalDepth / float(blockCount);
}

float PCF_Internal(Texture2D shadowMap, DiskSamples diskSamples, float texelSize, float2 shadowUV, float flagDepth, float simpleScale) {
    float sum = 0.0;
    for (int i = 0; i < NUM_SAMPLES; i++) 
    {
        float2 simpleUV = shadowUV + diskSamples.Samples[i] * texelSize * simpleScale;
        float shadowMapDepth = shadowMap.SampleCmpLevelZero(gSamplerShadow, simpleUV, flagDepth).r;
        sum += shadowMapDepth;
    }
    return sum / float(NUM_SAMPLES);
}


//The penumbra diameter is calculated using similar triangles and passed to the PCF function to adjust its filter kernel size.
float PCSS(Texture2D shadowMap, float4 coords) 
{
    coords.xyz /= coords.w;
    //caculate poisson disk samples
    DiskSamples poissonDisk = poissonDiskSamples(coords.xy);

    float lightSize = 30;
        
    uint width, height, numMips;
    shadowMap.GetDimensions(0, width, height, numMips);
    // Texel size.
    float dx = 1.0f / (float)width;

    // STEP 1: avg blocker depth
    float zBlocker = findBlocker(shadowMap, poissonDisk, dx, coords.xy, coords.z);
    if (zBlocker < EPS)
    { //No Occlusion   
        return 1.0;
    }

    if (zBlocker > 1.0 + EPS) {
        return 0.0;
    }

    // STEP 2: penumbra size 
    float penumbraScale = (coords.z - zBlocker) / zBlocker;


    // STEP 3: filtering  
    return PCF_Internal(shadowMap, poissonDisk, dx, coords.xy, coords.z, penumbraScale* lightSize);

}
