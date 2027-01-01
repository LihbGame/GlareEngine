#include "SkyComposite.hlsli"

Texture2DMS<float> SceneDepth : register(t1);

float4 main(float4 position : SV_Position, float3 ray : TEXCOORD0, uint index : SV_SampleIndex) : SV_Target
{
    uint2 pixel = uint2(position.xy);
    float depth = SceneDepth.Load(pixel, index);
    if (depth == Simulation.z)
        return CompositeSky(pixel, ray);

    // The MSAA cloud march has no depth limit. Do not blend its full
    // background column over covered samples at silhouettes.
    uint width, height, samples;
    SceneDepth.GetDimensions(width, height, samples);
    return CompositeSurface(position.xy / float2(width, height), depth, ray, float4(0, 0, 0, 1));
}
