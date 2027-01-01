#include "OceanAtmosphere.hlsli"

struct OceanSkyOutput
{
    float4 color : SV_Target0;
    float2 motionVector : SV_Target1;
};

OceanSkyOutput main(float4 position : SV_Position, float3 ray : TEXCOORD0)
{
    float3 dir = normalize(ray);
    float4 curClip = mul(float4(dir, 0.0), ViewProj);
    float4 prevClip = mul(float4(dir, 0.0), PrevViewProj);
    float2 cancelJitter = Jitter.zw - Jitter.xy;

    float2 mv = 0.0;
    if (abs(curClip.w) > 1e-5 && abs(prevClip.w) > 1e-5)
    {
        mv = (((prevClip.xy / prevClip.w) - (curClip.xy / curClip.w)) - cancelJitter) * float2(0.5, -0.5);
        mv = clamp(mv, -2.0, 2.0);
    }

    OceanSkyOutput output;
    // When volumetric clouds are active, clouds composite the sky later; still output sky motion vectors.
    output.color = Simulation.z > 0.0
        ? float4(0.0, 0.0, 0.0, 1.0)
        : float4((dir.y < 0.0 ? OceanBackground(dir, Sun, Eye.y) : SkyRadiance(dir, false)) * Optics.w, 1.0);
    output.motionVector = mv;
    return output;
}
