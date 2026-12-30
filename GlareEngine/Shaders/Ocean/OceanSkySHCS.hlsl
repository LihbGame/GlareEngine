#include "OceanCommon.hlsli"

// Reduces the 32x32 SkyEnv mip-3 seed down to 16..1 and projects the upper hemisphere
// into 9 L2 spherical harmonic irradiance coefficients (divided by pi).
Texture2D<float4> SkyEnvSeed : register(t0);
RWTexture2D<float4> SkyEnvMip4 : register(u0);
RWTexture2D<float4> SkyEnvMip5 : register(u1);
RWTexture2D<float4> SkyEnvMip6 : register(u2);
RWTexture2D<float4> SkyEnvMip7 : register(u3);
RWTexture2D<float4> SkyEnvMip8 : register(u4);
RWTexture2D<float4> SkySH : register(u5);

groupshared float4 Tile[32 * 32];

float4 ReduceTile(uint idx, uint stride)
{
    return 0.25 * (Tile[idx] + Tile[idx + stride]
        + Tile[idx + 32u * stride] + Tile[idx + 33u * stride]);
}

float EvalSHBasis(uint k, float3 d)
{
    switch (k)
    {
    case 0u: return 0.282095;
    case 1u: return 0.488603 * d.y;
    case 2u: return 0.488603 * d.z;
    case 3u: return 0.488603 * d.x;
    case 4u: return 1.092548 * d.x * d.y;
    case 5u: return 1.092548 * d.y * d.z;
    case 6u: return 0.315392 * (3.0 * d.z * d.z - 1.0);
    case 7u: return 1.092548 * d.x * d.z;
    default: return 0.546274 * (d.x * d.x - d.y * d.y);
    }
}

float IrradianceBandWeight(uint k)
{
    if (k == 0u) return 1.0;
    if (k <= 3u) return 2.0 / 3.0;
    return 0.25;
}

[numthreads(32, 32, 1)]
void main(uint2 gtid : SV_GroupThreadID)
{
    uint idx = gtid.y * 32u + gtid.x;
    float4 sampleVal = SkyEnvSeed[gtid];
    Tile[idx] = sampleVal;

    // 1. Complete the prefiltered mip pyramid (16, 8, 4, 2, 1).
    GroupMemoryBarrierWithGroupSync();
    if (all((gtid & 1u) == 0u))
    {
        float4 v = ReduceTile(idx, 1u);
        Tile[idx] = v;
        SkyEnvMip4[gtid >> 1] = v;
    }

    GroupMemoryBarrierWithGroupSync();
    if (all((gtid & 3u) == 0u))
    {
        float4 v = ReduceTile(idx, 2u);
        Tile[idx] = v;
        SkyEnvMip5[gtid >> 2] = v;
    }

    GroupMemoryBarrierWithGroupSync();
    if (all((gtid & 7u) == 0u))
    {
        float4 v = ReduceTile(idx, 4u);
        Tile[idx] = v;
        SkyEnvMip6[gtid >> 3] = v;
    }

    GroupMemoryBarrierWithGroupSync();
    if (all((gtid & 15u) == 0u))
    {
        float4 v = ReduceTile(idx, 8u);
        Tile[idx] = v;
        SkyEnvMip7[gtid >> 4] = v;
    }

    GroupMemoryBarrierWithGroupSync();
    if (idx == 0u)
    {
        SkyEnvMip8[uint2(0, 0)] = ReduceTile(0u, 16u);
    }

    // 2. Project the stereographic hemisphere into L2 SH irradiance (with exact dOmega).
    float2 uv = (float2(gtid) + 0.5) / float(OceanSkyEnvSeedResolution);
    float2 p = 2.0 * uv - 1.0;
    float r2 = dot(p, p);

    float3 dUpper = float3(0.0, 1.0, 0.0);
    float3 dLower = float3(0.0, -1.0, 0.0);
    float3 radUpper = 0.0;
    float3 radLower = 0.0;

    if (r2 <= 1.0)
    {
        float inv = 1.0 / (1.0 + r2);
        dUpper = float3(2.0 * p.x * inv, (1.0 - r2) * inv, 2.0 * p.y * inv);
        dLower = float3(dUpper.x, -dUpper.y, dUpper.z);

        float dp = 2.0 / float(OceanSkyEnvSeedResolution);
        float dOmega = 4.0 * inv * inv * (dp * dp);

        // Softly compress isolated forward-scattered cloud peaks so diffuse ambient stays steady.
        float3 L = max(sampleVal.rgb, 0.0);
        float peak = max(L.r, max(L.g, L.b));
        L /= (1.0 + 0.08 * peak);

        radUpper = L * dOmega;
        // Soft ocean lower-hemisphere bounce avoids horizon step ringing in L2 SH.
        radLower = (L * float3(0.04, 0.12, 0.17)) * dOmega;
    }

    // Reuse Tile[1024] to reduce each of the 9 SH coefficients cleanly.
    [unroll]
    for (uint k = 0u; k < 9u; ++k)
    {
        GroupMemoryBarrierWithGroupSync();
        float bUp = EvalSHBasis(k, dUpper);
        float bLo = EvalSHBasis(k, dLower);
        Tile[idx] = float4(radUpper * bUp + radLower * bLo, 0.0);

        [unroll]
        for (uint step = 512u; step > 0u; step >>= 1u)
        {
            GroupMemoryBarrierWithGroupSync();
            if (idx < step)
                Tile[idx] += Tile[idx + step];
        }

        if (idx == 0u)
        {
            float3 coeff = Tile[0].rgb * IrradianceBandWeight(k);
            SkySH[uint2(k, 0u)] = float4(coeff, 0.0);
        }
    }
}
