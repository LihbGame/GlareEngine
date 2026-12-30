#include "CloudCommon.hlsli"

Texture2D<float4> CloudView : register(t0);
Texture2D<float> SceneDepth : register(t1);

float4 main(float4 position : SV_Position, float3 ray : TEXCOORD0) : SV_Target
{
    int3 coord = int3(position.xy, 0);
    float4 cloud = CloudView.Load(coord);
    if (CloudControl.w > 0.0 && SceneDepth.Load(coord) != Simulation.z)
        return float4(cloud.rgb, 1.0 - cloud.a);

    float3 direction = normalize(ray);
    float3 clearSky = Eye.w > 0.0 ? OceanBackground(direction, Sun, Eye.y)
                                  : SkyRadiance(direction, false, Sun, Eye.y);
    return float4(clearSky * cloud.a + cloud.rgb, 1.0);
}
