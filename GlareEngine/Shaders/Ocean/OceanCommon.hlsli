#ifndef OCEAN_COMMON_HLSLI
#define OCEAN_COMMON_HLSLI
#include "OceanConfig.hlsli"

cbuffer OceanConstants : register(b0)
{
    float4x4 ViewProj;
    float4x4 InvViewProj;
    float4x4 PrevViewProj;
    float4 Eye;         // camera position, extinction multiplier
    float4 Wind;        // direction XZ, speed at 10 m, amplitude
    float4 Waves;       // choppiness, foam threshold, decay, scattering
    float4 Simulation;  // time, step, cascade (clouds enabled on draw), reset
    float4 Lengths;     // patch lengths, crest sharpness
    float4 Sun;
    float4 Optics;      // foam, ripples, haze, sky visibility
    float4 Grid;        // sectors, rings, radius, foam frequency
    float4 TrailCenter; // current and previous centers in material coordinates
    float4 Spectrum;    // fetchKm, swellFactor, crossSwellWeight, crossSwellAngleRad
    float4 Appearance;  // glintStrength, gustStrength, waterType [0..3], asymmetry
    float4 Jitter;      // curJitter.xy, prevJitter.xy
    float4 SkyZenith;   // legacy clear-sky samples kept for Lake compatibility
    float4 SkySunward;
    float4 SkyAntiSun;
    float4 SkyCross;
};

static const float TrailExtent = OceanTrailResolution * OceanTrailSpacing;

float BreakingFoam(float compression)
{
    return smoothstep(Waves.y + 0.09, Waves.y + 0.23, compression) * smoothstep(2.0, 10.0, Wind.z);
}

float2 FoamDrift()
{
    return Wind.xy * (0.015 * Wind.z);
}

struct OceanVertex
{
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float2 baseXZ : TEXCOORD1;
    float4 curClip : TEXCOORD2;
    float4 prevClip : TEXCOORD3;
};

float2 CascadeAxis(uint cascade)
{
    return cascade == 0 ? float2(1, 0) :
        (cascade == 1 ? float2(0.8571673, 0.5150381) : float2(0.7986355, -0.6018150));
}

float2 ToLocalXZ(float2 world, uint cascade)
{
    float2 axis = CascadeAxis(cascade);
    return float2(dot(world, axis), dot(world, float2(-axis.y, axis.x)));
}

float2 ToWorldXZ(float2 local, uint cascade)
{
    float2 axis = CascadeAxis(cascade);
    return local.x * axis + local.y * float2(-axis.y, axis.x);
}

// Rotate a symmetric 2x2 covariance (cxx, cyy, cxy) from cascade-local into world XZ.
float3 CovarianceToWorld(float3 cov, uint cascade)
{
    float2 axis = CascadeAxis(cascade);
    float c = axis.x;
    float s = axis.y;
    float c2 = c * c;
    float s2 = s * s;
    float cs = c * s;
    return float3(
        c2 * cov.x - 2.0 * cs * cov.z + s2 * cov.y,
        s2 * cov.x + 2.0 * cs * cov.z + c2 * cov.y,
        cs * (cov.x - cov.y) + (c2 - s2) * cov.z);
}

float2 OceanUV(float2 baseXZ, uint cascade)
{
    // Bend each periodic domain slowly in world space, keeping the FFT seam continuous.
    float2 p = ToLocalXZ(baseXZ, cascade) / Lengths[cascade];
    p += 0.037 * sin(p.yx * float2(1.73, 2.41) + p.xy * float2(0.87, -0.53));
    return p + 0.5 / OceanResolution;
}

// Evaluate L2 spherical harmonic irradiance from the 9-coefficient buffer.
float3 EvaluateSkySH(Texture2D<float4> skySH, float3 n)
{
    float3 c0 = skySH.Load(int3(0, 0, 0)).rgb;
    float3 c1 = skySH.Load(int3(1, 0, 0)).rgb;
    float3 c2 = skySH.Load(int3(2, 0, 0)).rgb;
    float3 c3 = skySH.Load(int3(3, 0, 0)).rgb;
    float3 c4 = skySH.Load(int3(4, 0, 0)).rgb;
    float3 c5 = skySH.Load(int3(5, 0, 0)).rgb;
    float3 c6 = skySH.Load(int3(6, 0, 0)).rgb;
    float3 c7 = skySH.Load(int3(7, 0, 0)).rgb;
    float3 c8 = skySH.Load(int3(8, 0, 0)).rgb;

    float3 result = c0 * 0.282095
        + c1 * (0.488603 * n.y)
        + c2 * (0.488603 * n.z)
        + c3 * (0.488603 * n.x)
        + c4 * (1.092548 * n.x * n.y)
        + c5 * (1.092548 * n.y * n.z)
        + c6 * (0.315392 * (3.0 * n.z * n.z - 1.0))
        + c7 * (1.092548 * n.x * n.z)
        + c8 * (0.546274 * (n.x * n.x - n.y * n.y));
    return max(result, 0.0);
}
#endif
