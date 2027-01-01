#include "CloudCommon.hlsli"

Texture2D<float4> CloudView : register(t0);

float4 CompositeSky(uint2 pixel, float3 ray)
{
    float4 cloud = float4(0, 0, 0, 1);
    if (CloudControl.z > 0.0)
        cloud = CloudView.Load(int3(pixel, 0));
    float3 direction = normalize(ray);
    float3 sky = Eye.w > 0.0 && direction.y < 0.0 ? OceanBackground(direction, Sun, Eye.y)
                             : SkyRadiance(direction, false);
    return float4(sky * cloud.a + cloud.rgb, 1.0);
}

// Preserve premultiplied alpha when adding air in front of opaque geometry.
float4 CompositeSurface(float2 uv, float depth, float3 ray, float4 cloud)
{
    float2 ndc = uv * float2(2, -2) + float2(-1, 1);
    float4 world = mul(float4(ndc, depth, 1), InvViewProj);
    float distanceKm = length(world.xyz / world.w - Eye.xyz) * 0.001;
    float3 transmission;
    float3 air = AerialPerspective(normalize(ray), distanceKm, transmission);
    return float4(cloud.rgb + cloud.a * air, 1.0 - cloud.a * transmission.x);
}
