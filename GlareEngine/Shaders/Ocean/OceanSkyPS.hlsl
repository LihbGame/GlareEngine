#include "OceanAtmosphere.hlsli"

float4 main(float4 position : SV_Position, float3 ray : TEXCOORD0) : SV_Target
{
    return float4(SkyRadiance(normalize(ray), false, Sun, Eye.y) * Optics.w, 1.0);
}
