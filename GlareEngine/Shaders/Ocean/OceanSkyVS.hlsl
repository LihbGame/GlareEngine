#include "OceanCommon.hlsli"

float4 main(uint id : SV_VertexID, out float3 ray : TEXCOORD0) : SV_Position
{
    float2 ndc = float2(id & 2, (id << 1) & 2) * 2.0 - 1.0;
    float4 clip = float4(ndc, 0.0, 1.0);
    float4 world = mul(clip, InvViewProj);
    ray = world.xyz - Eye.xyz * world.w;
    return clip;
}
