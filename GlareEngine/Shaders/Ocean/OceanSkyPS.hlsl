#include "OceanAtmosphere.hlsli"

float4 main(float4 position : SV_Position, float3 ray : TEXCOORD0) : SV_Target
{
    return float4(OceanBackground(normalize(ray), Sun, Eye.y) * Optics.w, 1.0);
}
