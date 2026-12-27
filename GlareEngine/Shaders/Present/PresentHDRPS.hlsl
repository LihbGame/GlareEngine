#include "PresentCommon.hlsli"

Texture2D<float3> ColorTex : register(t0);

float3 main(float4 position : SV_Position) : SV_Target0
{
    return DitherDisplay10(ColorTex[(int2)position.xy], position.xy);
}
