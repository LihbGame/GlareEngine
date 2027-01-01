#include "SkyComposite.hlsli"

Texture2D<float> SceneDepth : register(t1);

float4 main(float4 position : SV_Position, float3 ray : TEXCOORD0) : SV_Target
{
    int3 coord = int3(position.xy, 0);
    float depth = SceneDepth.Load(coord);
    if (depth == Simulation.z)
        return CompositeSky(coord.xy, ray);

    float4 cloud = float4(0, 0, 0, 1);
    if (CloudControl.z > 0.0)
        cloud = CloudView.Load(coord);
    // The ocean already applies perspective at its displaced surface.
    if (Eye.w > 0.0)
        return float4(cloud.rgb, 1.0 - cloud.a);

    uint width, height;
    SceneDepth.GetDimensions(width, height);
    return CompositeSurface(position.xy / float2(width, height), depth, ray, cloud);
}
