#include "CloudCommon.hlsli"

float4 main(uint id : SV_VertexID, out float3 ray : TEXCOORD0) : SV_Position
{
    float2 ndc = float2(id & 2, (id << 1) & 2) * 2.0 - 1.0;
    ray = ViewRay(ndc);
    return float4(ndc, Simulation.z, 1.0);
}
