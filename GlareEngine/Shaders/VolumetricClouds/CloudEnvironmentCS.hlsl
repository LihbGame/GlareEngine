#include "CloudMarch.hlsli"

RWTexture2D<float4> Reflection : register(u0);
RWTexture2D<float> Shadow : register(u1);

float SunVisibility(float2 xz)
{
    float2 segment = CloudInterval(0.0, Sun.y);
    if (segment.y <= segment.x)
        return 1.0;
    float dt = (segment.y - segment.x) / 48.0;
    float depth = 0.0;
    [loop]
    for (int i = 0; i < 48; ++i)
    {
        float3 pos = float3(xz.x, 0, xz.y) + Sun.xyz * (segment.x + (i + 0.5) * dt);
        float rain;
        depth += CloudExtinction(pos, CloudHeight(pos), 0.0, rain) * dt;
        if (depth > 6.0)
            break;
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
    float distance;
    Reflection[pixel] = r2 > 1.0 ? float4(0, 0, 0, 1) : TraceCloud(ray, 0.5, true, distance);
}
