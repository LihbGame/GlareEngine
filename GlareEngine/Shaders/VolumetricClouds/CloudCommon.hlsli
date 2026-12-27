#ifndef CLOUD_COMMON_HLSLI
#define CLOUD_COMMON_HLSLI

#include "CloudAtmosphere.hlsli"

cbuffer CloudConstants : register(b0)
{
    float4x4 InvViewProj;
    float4x4 CloudPrevViewProj;
    float4 Eye;
    float4 Sun;          // Direction to light, intensity
    float4 Wind;         // Horizontal direction, speed
    float4 Simulation;   // Time, time step, far clip depth, haze
    float4 CloudShape;   // Coverage, extinction scale, base, thickness
    float4 CloudControl; // Erosion, rain, step budget, scene depth available
    float4 CloudFrame;   // Frame index, history valid, inverse full resolution
    float4 Drift;        // Horizontal wind displacement and shear direction
};

float3 ViewRay(float2 ndc)
{
    float4 world = mul(float4(ndc, Simulation.z, 1), InvViewProj);
    return world.xyz - Eye.xyz * world.w;
}
#endif
