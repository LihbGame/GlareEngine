// One-time bake. The first 16 slices also fill a 4x4 grid of weather tiles.
RWTexture2DArray<float4> ShapeNoise : register(u0);
RWTexture2D<float4> Weather : register(u1);

// Periods are powers of two. Wrap lattice coordinates, never the local offset.
float3 CloudHash(int3 cell, uint period)
{
    uint3 p = asuint(cell) & (period - 1u);
    p = p * 1664525u + 1013904223u;
    p.x += p.y * p.z;
    p.y += p.z * p.x;
    p.z += p.x * p.y;
    p ^= p >> 16;
    p.x += p.y * p.z;
    p.y += p.z * p.x;
    p.z += p.x * p.y;
    return float3(p >> 8) * (1.0 / 16777216.0);
}

float GradientNoise(float3 uvw, uint period)
{
    float3 p = uvw * period;
    int3 cell = int3(floor(p));
    float3 f = frac(p);
    float3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float sum = 0;
    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        int3 corner = int3(i & 1, (i >> 1) & 1, i >> 2);
        float3 g = 2.0 * CloudHash(cell + corner, period) - 1.0;
        float3 w = lerp(1.0 - u, u, float3(corner));
        sum += dot(g, f - corner) * w.x * w.y * w.z;
    }
    return sum;
}

float Worley(float3 uvw, uint period)
{
    float3 p = uvw * period;
    int3 cell = int3(floor(p));
    float3 f = frac(p);
    float nearest = 1.0;
    [loop]
    for (int z = -1; z <= 1; ++z)
    [unroll]
    for (int y = -1; y <= 1; ++y)
    [unroll]
    for (int x = -1; x <= 1; ++x)
    {
        int3 offset = int3(x, y, z);
        float3 v = offset + CloudHash(cell + offset, period) - f;
        nearest = min(nearest, dot(v, v));
    }
    return 1.0 - sqrt(nearest);
}

float4 BakeWeather(float2 uv)
{
    float3 p = float3(uv, 0.347);
    float coverage = 0.5 + GradientNoise(p, 8) + 0.54 * GradientNoise(p, 16)
        + 0.27 * GradientNoise(p, 32) + 0.13 * GradientNoise(p, 64);
    float type = 0.64 + GradientNoise(p.zxy, 8) + 0.55 * GradientNoise(p.zxy, 16);

    // Perpendicular gradient of a scalar potential gives a divergence-free warp.
    const float3 d = float3(1.0 / 512.0, 0, 0);
    float2 curl = float2(GradientNoise(p + d.yxy, 64) - GradientNoise(p - d.yxy, 64),
                         GradientNoise(p - d, 64) - GradientNoise(p + d, 64));
    return saturate(float4(coverage, type, 0.5 + 2.0 * curl));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    float3 p = (float3(id) + 0.5) / 128.0;
    float perlin = 0.56 * GradientNoise(p, 4) + 0.27 * GradientNoise(p, 8)
        + 0.12 * GradientNoise(p, 16) + 0.05 * GradientNoise(p, 32);
    float3 cells = float3(Worley(p, 8), Worley(p, 16), Worley(p, 32));
    float billows = dot(cells, float3(0.625, 0.25, 0.125));
    ShapeNoise[id] = saturate(float4(0.5 + 1.15 * perlin + 0.53 * (billows - 0.47), cells));

    if (id.z < 16)
    {
        uint2 texel = id.xy + 128 * uint2(id.z & 3, id.z >> 2);
        Weather[texel] = BakeWeather((texel + 0.5) / 512.0);
    }
}
