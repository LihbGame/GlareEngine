// Rebuild on first use or a seed/profile change. The first 16 slices also fill a 4x4 grid of weather tiles.
RWTexture2DArray<float4> ShapeNoise : register(u0);
RWTexture2D<float4> Weather : register(u1);

cbuffer NoiseConstants : register(b0)
{
    uint NoiseSeed;
    uint NoiseProfile; // 0: Classic, 1: Billows, 2: Broken, 3: Original, 4: Cauliflower
};

// Periods are powers of two. Wrap lattice coordinates, never the local offset.
float3 CloudHash(int3 cell, uint period)
{
    uint3 p = asuint(cell) & (period - 1u);
    p ^= NoiseSeed * uint3(747796405u, 2891336453u, 277803737u);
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

// A periodic field of overlapping spheres. Each cell carries a parent and
// eight smaller lobes anchored to it. Evaluate the union only at bake time.
float CauliflowerClusters(float3 uvw)
{
    float3 p = 4.0 * uvw;
    int3 cell = int3(floor(p));
    float3 f = frac(p);
    float field = -0.30;
    [loop]
    for (int i = 0; i < 27; ++i)
    {
        int3 offset = int3(i % 3, (i / 3) % 3, i / 9) - 1;
        int3 id = cell + offset;
        float3 delta = f - offset - lerp(0.12, 0.88, CloudHash(id, 4));
        float radius = 0.32 + 0.15 * CloudHash(id + 1, 4).x;
        float dist = length(delta);
        // A child can reach at most 1.52 parent radii from the centre.
        if (dist + field >= 1.52 * radius)
            continue;
        field = max(field, radius - dist);
        [unroll]
        for (int j = 0; j < 8; ++j)
        {
            int3 octant = int3(j & 1, (j >> 1) & 1, j >> 2);
            float3 rand = CloudHash(2 * id + octant, 8);
            float3 dir = normalize((2.0 * octant - 1.0) * (0.12 + rand));
            float r = radius * (0.46 + 0.22 * rand.y);
            field = max(field, r - length(delta - dir * (0.84 * radius)));
        }
    }
    return saturate(0.56 + 1.85 * field);
}

float4 BakeWeather(float2 uv)
{
    float3 p = float3(uv, 0.347);
    float coverage = 0.5 + GradientNoise(p, 8) + 0.54 * GradientNoise(p, 16)
        + 0.27 * GradientNoise(p, 32) + 0.13 * GradientNoise(p, 64);
    float type = 0.64 + GradientNoise(p.zxy, 8) + 0.55 * GradientNoise(p.zxy, 16);

    float precipitation = 0.45 + GradientNoise(p.yzx + 0.17, 8)
                        + 0.38 * GradientNoise(p + 0.62, 16);
    float variation = 0.5 + GradientNoise(p + 0.81, 32);
    return saturate(float4(coverage, type, precipitation, variation));
}

float4 BakeShape(float3 p)
{
    [branch]
    if (NoiseProfile == 3)
    {
        float perlin = 0.56 * GradientNoise(p, 4) + 0.27 * GradientNoise(p, 8)
            + 0.12 * GradientNoise(p, 16) + 0.05 * GradientNoise(p, 32);
        float3 cells = float3(Worley(p, 8), Worley(p, 16), Worley(p, 32));
        float billows = dot(cells, float3(0.625, 0.25, 0.125));
        return saturate(float4(0.5 + 1.15 * perlin + 0.53 * (billows - 0.47), cells));
    }

    float perlin = 0.54 * GradientNoise(p, 4) + 0.28 * GradientNoise(p, 8)
                 + 0.13 * GradientNoise(p, 16) + 0.05 * GradientNoise(p, 32);
    float3 cells = float3(Worley(p, 8), Worley(p.zxy + 0.32, 16), Worley(p.yzx + 0.19, 32));

    // All fields have integer periods on the unit cube, including the
    // anisotropic noise. Changing profile leaves the weather layout intact.
    if (NoiseProfile == 4)
    {
        // Remap Perlin against the gaps in the cellular field. Keep the
        // finer Worley octaves independent for surface erosion.
        float lower = 0.90 * (1.0 - CauliflowerClusters(p));
        float core = saturate((0.74 + 0.44 * perlin - lower) / (1.0 - lower));
        return float4(core, cells);
    }
    if (NoiseProfile == 1)
    {
        // Larger cellular lobes grow in clusters, with smaller lobes on top.
        float lobes = Worley(p + float3(0.21, 0.54, 0.86), 4);
        float lift = saturate(0.5 + 1.5 * GradientNoise(p.zxy + 0.47, 4));
        perlin = 0.84 * perlin + (lobes - 0.46) * (0.18 + 0.24 * lift);
        cells = lerp(cells, float3(lobes, cells.xy), 0.34 + 0.30 * lift);
    }
    else if (NoiseProfile == 2)
    {
        // Elongated, fractured banks. Intermittent ridges cut channels
        // through the broad mass while retaining smaller detached tufts.
        float3 q = p * float3(1.0, 2.0, 2.0);
        float ridge = abs(GradientNoise(q + 0.73, 8));
        float pockets = GradientNoise(q.yzx + 0.23, 4);
        perlin = 0.60 * perlin + 0.43 * pockets + 0.40 * (ridge - 0.16);
        cells = lerp(cells, cells.yzz, 0.50);
    }

    // Worley returns one minus distance. Raise the lower bound in the
    // valleys, preserving dense Perlin cores instead of adding white peaks.
    float valleys = 1.0 - dot(cells, float3(0.625, 0.25, 0.125));
    float floorValue = 0.46 * valleys;
    float mass = saturate((0.53 + 1.10 * perlin - floorValue) / (1.0 - floorValue));
    return float4(mass, cells);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    float3 p = (float3(id) + 0.5) / 128.0;
    ShapeNoise[id] = BakeShape(p);

    if (id.z < 16)
    {
        uint2 texel = id.xy + 128 * uint2(id.z & 3, id.z >> 2);
        Weather[texel] = BakeWeather((texel + 0.5) / 512.0);
    }
}
