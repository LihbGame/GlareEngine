#ifndef OCEAN_COMMON_HLSLI
#define OCEAN_COMMON_HLSLI
#include "OceanConfig.hlsli"

cbuffer OceanConstants : register(b0)
{
    float4x4 ViewProj;
    float4x4 InvViewProj;
    float4 Eye;         // camera position, extinction multiplier
    float4 Wind;        // direction XZ, speed at 10 m, amplitude
    float4 Waves;       // choppiness, foam threshold, decay, scattering
    float4 Simulation;  // time, step, cascade (clouds enabled on draw), reset
    float4 Lengths;     // patch lengths, crest sharpness
    float4 Sun;
    float4 Optics;      // foam, ripples, haze, sky visibility
    float4 Grid;        // sectors, rings, radius, foam frequency
    float4 TrailCenter; // current and previous centers in material coordinates
    float4 SkyZenith;   // pre-integrated clear-sky hemisphere radiance samples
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

float2 OceanUV(float2 baseXZ, uint cascade)
{
    // Bend each periodic domain slowly in world space, keeping the FFT seam continuous.
    float2 p = ToLocalXZ(baseXZ, cascade) / Lengths[cascade];
    p += 0.037 * sin(p.yx * float2(1.73, 2.41) + p.xy * float2(0.87, -0.53));
    return p + 0.5 / OceanResolution;
}
#endif
