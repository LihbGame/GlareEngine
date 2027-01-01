#ifndef CLOUD_COMMON_HLSLI
#define CLOUD_COMMON_HLSLI

#include "CloudAtmosphere.hlsli"

cbuffer CloudConstants : register(b0)
{
    float4x4 InvViewProj;
    float4x4 CloudPrevViewProj;
    float4 Eye;          // Camera position, ocean background enabled
    float4 Sun;          // Direction to light, intensity
    float3 Wind;         // Horizontal direction and speed
    float CloudNoiseProfile; // Same index as NoiseProfile in CloudNoiseCS
    float4 Simulation;   // Integrated wind travel, time step, far clip depth, haze
    float4 CloudShape;   // Coverage, extinction scale, base, thickness
    float4 CloudControl; // Erosion, rain, step budget, scene depth available
    float2 CloudFrame;   // Frame index, history valid
    float2 CloudDetailStrength; // Body relief, thin-edge detail
    float4 Drift;        // Horizontal wind displacement and shear direction
    float4 CloudAmounts; // Cumulus, stratocumulus, altocumulus, cirrus
    float4 CloudLook;    // Beer-Powder strength, sunset color, iridescence, rim glow
};

float3 ViewRay(float2 ndc)
{
    float4 world = mul(float4(ndc, Simulation.z, 1), InvViewProj);
    return world.xyz - Eye.xyz * world.w;
}
#endif
