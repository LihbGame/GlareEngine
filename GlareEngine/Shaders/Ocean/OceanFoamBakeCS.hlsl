#include "OceanCommon.hlsli"

// Synthesizes a 1024x1024 seamless tileable organic sea-foam microstructure atlas once at startup:
//   R: billowy turbulent froth clouds & fibrous fluid wisps (dense whitecap body)
//   G: densely packed 3D spherical micro-bubbles across three fine scales
//   B: sparse irregular elongated draining lace (avoids uniform honeycomb/Swiss-cheese holes)
//   A: combined 3D relief height (plump frothy billows + micro-bubble domes) for normals & parallax
RWTexture2D<float4> FoamAtlasMip0 : register(u0);
RWTexture2D<float4> FoamAtlasMip1 : register(u1);
RWTexture2D<float4> FoamAtlasMip2 : register(u2);
RWTexture2D<float4> FoamAtlasMip3 : register(u3);
RWTexture2D<float4> FoamAtlasSeed : register(u4);

groupshared float4 Patch[64];

float4 AverageQuad(uint lane, uint stride)
{
    return 0.25 * (Patch[lane] + Patch[lane + stride]
        + Patch[lane + 8u * stride] + Patch[lane + 9u * stride]);
}

int2 WrapCell(int2 c, int period)
{
    int2 r = c % period;
    return select(r < 0, r + period, r);
}

float3 HashCell(int2 cell, uint seed)
{
    uint2 u = asuint(cell);
    uint h0 = (u.x * 0x8da6b343u) ^ (u.y * 0xd8163841u) ^ (seed * 0x9e3779b9u);
    h0 = (h0 ^ (h0 >> 16)) * 0x7feb352du;
    h0 = (h0 ^ (h0 >> 15)) * 0x846ca68bu;
    uint h1 = (h0 ^ 0x91e10da5u) * 0x27d4eb2du;
    h1 ^= h1 >> 15;
    uint h2 = (h1 ^ 0x517cc1b7u) * 0x165667b1u;
    h2 ^= h2 >> 16;
    return float3(h0 >> 8, h1 >> 8, h2 >> 8) * (1.0 / 16777216.0);
}

float TileValueNoise(float2 uv, int period, uint seed)
{
    float2 p = uv * float(period);
    int2 i0 = int2(floor(p));
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);

    float n00 = HashCell(WrapCell(i0 + int2(0, 0), period), seed).x;
    float n10 = HashCell(WrapCell(i0 + int2(1, 0), period), seed).x;
    float n01 = HashCell(WrapCell(i0 + int2(0, 1), period), seed).x;
    float n11 = HashCell(WrapCell(i0 + int2(1, 1), period), seed).x;
    return lerp(lerp(n00, n10, f.x), lerp(n01, n11, f.x), f.y);
}

float TileFbm(float2 uv, int basePeriod, uint seed)
{
    float sum = 0.0;
    float amp = 0.52;
    float norm = 0.0;
    int per = basePeriod;
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        sum += amp * TileValueNoise(uv, per, seed + i * 37u);
        norm += amp;
        per *= 2;
        amp *= 0.5;
    }
    return sum / norm;
}

float TileRidgedFbm(float2 uv, int basePeriod, uint seed)
{
    float sum = 0.0;
    float amp = 0.55;
    float norm = 0.0;
    int per = basePeriod;
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        float n = TileValueNoise(uv, per, seed + i * 59u);
        float ridge = 1.0 - abs(2.0 * n - 1.0);
        ridge = ridge * ridge;
        sum += amp * ridge;
        norm += amp;
        per *= 2;
        amp *= 0.5;
    }
    return sum / norm;
}

// Sparse organic hole generator: only a small random subset of warped cells punch clean tears
// instead of creating a uniform honeycomb across the entire texture.
// Returns float2(holeCutout, rimBuildup).
float2 TileSparseTears(float2 uv, int period, uint seed, float holeChance)
{
    float2 p = uv * float(period);
    int2 cell = int2(floor(p));
    float2 f = frac(p);
    float cutout = 0.0;
    float rim = 0.0;

    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            int2 off = int2(x, y);
            float3 rnd = HashCell(WrapCell(cell + off, period), seed);
            if (rnd.z > holeChance)
                continue;
            float2 center = float2(off) + 0.16 + 0.68 * rnd.xy;
            float2 d = f - center;
            // Randomly orient and elongate each tear so openings feel stretched by water flow.
            float ang = rnd.x * 6.2831853;
            float sa, ca;
            sincos(ang, sa, ca);
            float2 dr = float2(ca * d.x - sa * d.y, sa * d.x + ca * d.y);
            float aspect = lerp(1.25, 2.25, frac(rnd.y * 5.7));
            dr.x /= aspect;
            float rad = lerp(0.16, 0.34, frac(rnd.z * 9.1));
            float dist = length(dr) / rad;

            float h = 1.0 - smoothstep(0.55, 1.05, dist);
            float r = smoothstep(0.65, 1.05, dist) * (1.0 - smoothstep(1.05, 1.65, dist));
            cutout = max(cutout, h);
            rim = max(rim, r);
        }
    }
    return float2(cutout, rim);
}

// Densely packed 3D spherical micro-bubbles with randomized diameters.
// Returns float2(bubbleCoverage, bubbleDomeHeight).
float2 TilePackedBubbles(float2 uv, int period, uint seed, float fillBias)
{
    float2 p = uv * float(period);
    int2 cell = int2(floor(p));
    float2 f = frac(p);
    float bestDome = 0.0;
    float bestCov = 0.0;

    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            int2 off = int2(x, y);
            float3 rnd = HashCell(WrapCell(cell + off, period), seed);
            if (rnd.z > fillBias)
                continue;
            float2 center = float2(off) + 0.14 + 0.72 * rnd.xy;
            float2 d = f - center;
            float rad = lerp(0.24, 0.52, frac(rnd.z * 7.31));
            float rNorm2 = dot(d, d) / (rad * rad);
            if (rNorm2 < 1.0)
            {
                float dome = sqrt(1.0 - rNorm2);
                float cov = smoothstep(1.0, 0.52, rNorm2);
                bestDome = max(bestDome, dome * lerp(0.65, 1.0, rnd.z));
                bestCov = max(bestCov, cov);
            }
        }
    }
    return float2(bestCov, bestDome);
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
    float2 uv = (float2(tid.xy) + 0.5) / float(OceanFoamAtlasResolution);

    // Multi-scale periodic fluid domain warp for natural billowing & fibrous foam motion.
    float2 warp0 = float2(TileValueNoise(uv, 4, 11u), TileValueNoise(uv, 4, 29u)) - 0.5;
    float2 warp1 = float2(TileValueNoise(uv, 10, 53u), TileValueNoise(uv, 10, 79u)) - 0.5;
    float2 warp2 = float2(TileValueNoise(uv, 24, 107u), TileValueNoise(uv, 24, 131u)) - 0.5;
    float2 uvFluid = uv + warp0 * 0.085 + warp1 * 0.032 + warp2 * 0.010;
    float2 uvFine = uv + warp1 * 0.016 + warp2 * 0.006;

    // 1. Billowy turbulent froth body & fibrous fluid wisps (NO cellular polka-dot grid!).
    float billowA = TileFbm(uvFluid, 6, 151u);
    float billowB = TileFbm(uvFine + float2(0.37, 0.19), 14, 193u);
    float wisps = TileRidgedFbm(uvFluid, 7, 241u);
    float fineWisps = TileRidgedFbm(uvFine, 18, 283u);
    float frothCloud = saturate(billowA * 0.48 + billowB * 0.24 + wisps * 0.22 + fineWisps * 0.14);

    // 2. Three nested scales of packed 3D micro-bubbles give authentic frothy texture close up.
    float2 bubA = TilePackedBubbles(uvFine, 44, 409u, 0.80);
    float2 bubB = TilePackedBubbles(uvFine + float2(0.19, 0.43), 92, 521u, 0.90);
    float2 bubC = TilePackedBubbles(uv + warp2 * 0.004, 172, 643u, 0.94);
    float microBubbleCov = saturate(max(bubA.x * 0.85, max(bubB.x * 0.92, bubC.x * 0.82)));
    float microBubbleDome = max(bubA.y * 0.86, max(bubB.y * 0.82, bubC.y * 0.65));

    // 3. Sparse elongated draining tears (only ~22% of cells open, with frothy pooled rims).
    float2 tearMed = TileSparseTears(uvFluid, 9, 719u, 0.24);
    float2 tearSmall = TileSparseTears(uvFine, 22, 827u, 0.18);
    float tearCut = saturate(tearMed.x * 0.88 + tearSmall.x * 0.62);
    float tearRim = saturate(tearMed.y * 0.75 + tearSmall.y * 0.55);

    // Ordered lacy erosion channel (B): creamy froth billows + fibrous wisps + pooled rims,
    // punctuated ONLY by sparse irregular stretched tears rather than uniform Swiss cheese.
    float sparseLace = saturate(
        frothCloud * 0.72
        + wisps * 0.22
        + tearRim * 0.26
        + microBubbleCov * 0.14
        - tearCut * (0.44 + 0.16 * (1.0 - wisps)));

    // Combined 3D relief height (A): plump billowing foam pillows + rim buildup + spherical bubble domes.
    float pillowHeight = saturate(frothCloud * 0.62 + wisps * 0.22 + tearRim * 0.24 - tearCut * 0.28);
    float reliefHeight = saturate(pillowHeight * 0.62 + microBubbleDome * (0.28 + 0.34 * pillowHeight));

    float4 value = float4(frothCloud, microBubbleCov, sparseLace, reliefHeight);
    Patch[lane] = value;
    FoamAtlasMip0[tid.xy] = value;

    GroupMemoryBarrierWithGroupSync();
    if (all((tid.xy & 1u) == 0u))
    {
        value = AverageQuad(lane, 1u);
        Patch[lane] = value;
        FoamAtlasMip1[tid.xy >> 1] = value;
    }

    GroupMemoryBarrierWithGroupSync();
    if (all((tid.xy & 3u) == 0u))
    {
        value = AverageQuad(lane, 2u);
        Patch[lane] = value;
        FoamAtlasMip2[tid.xy >> 2] = value;
    }

    GroupMemoryBarrierWithGroupSync();
    if (lane == 0u)
    {
        value = AverageQuad(0u, 4u);
        FoamAtlasMip3[tid.xy >> 3] = value;
        FoamAtlasSeed[tid.xy >> 3] = value;
    }
}

