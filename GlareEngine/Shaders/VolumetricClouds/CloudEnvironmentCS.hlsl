#include "CloudMarch.hlsli"

RWTexture2D<float4> Reflection : register(u0);
RWTexture2D<float> Shadow : register(u1);

float SunVisibility(float2 xz)
{
    if (CloudShape.x <= 0.0 || CloudShape.y <= 0.0)
        return 1.0;
    float depth = 0.0;
    [loop]
    for (int index = 0; index < 3; ++index)
    {
        bool high = index == 2;
        float amount = index == 0 ? max(CloudAmounts.x, CloudAmounts.y) : (high ? CloudAmounts.w : CloudAmounts.z);
        if (amount <= 0.0)
            continue;
        float2 layer = index == 0 ? CloudShape.zw : UpperLayer(high);
        float2 segment = CloudInterval(0.0, Sun.y, layer);
        if (segment.y <= segment.x)
            continue;
        int steps = index == 0 ? 48 : (high ? 4 : 8);
        float dt = (segment.y - segment.x) / steps;
        [loop]
        for (int i = 0; i < steps; ++i)
        {
            float t = segment.x + (i + 0.5) * dt;
            float3 pos = float3(xz.x, 0, xz.y) + Sun.xyz * t;
            float h = CloudHeight(pos, layer);
            float rain;
            float sigma;
            if (index == 0)
                sigma = CloudExtinction(pos, h, 0.0, rain).x;
            else
                sigma = UpperExtinction(pos.xz, h, high);
            depth += sigma * dt * DistanceFade(t);
            if (depth > 6.0)
                return exp(-depth);
        }
    }
    return exp(-depth);
}

[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
    uint2 size;
    Reflection.GetDimensions(size.x, size.y);
    float2 uv = (pixel + 0.5) / size;
    Shadow[pixel] = SunVisibility(Eye.xz + (uv - 0.5) * ShadowExtent);

    // Stereographic projection covers the hemisphere without an azimuth seam.
    float2 p = 2.0 * uv - 1.0;
    float r2 = dot(p, p);
    float3 ray = float3(2.0 * p.x, 1.0 - r2, 2.0 * p.y) / (1.0 + r2);
    float2 moments;
    Reflection[pixel] = r2 > 1.0 ? float4(0, 0, 0, 1) : TraceCloud(ray, 0.5, true, moments);
}
