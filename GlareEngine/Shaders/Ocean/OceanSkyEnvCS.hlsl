#include "OceanAtmosphere.hlsli"

Texture2D<float4> CloudReflection : register(t0);
SamplerState CloudClamp : register(s0);

RWTexture2D<float4> SkyEnvMip0 : register(u0);
RWTexture2D<float4> SkyEnvMip1 : register(u1);
RWTexture2D<float4> SkyEnvMip2 : register(u2);
RWTexture2D<float4> SkyEnvMip3 : register(u3);
RWTexture2D<float4> SkyEnvSeed : register(u4);

groupshared float4 Patch[64];

float4 AverageQuad(uint lane, uint stride)
{
    return 0.25 * (Patch[lane] + Patch[lane + stride]
        + Patch[lane + 8u * stride] + Patch[lane + 9u * stride]);
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
    float2 uv = (float2(tid.xy) + 0.5) / float(OceanSkyEnvResolution);
    float2 p = 2.0 * uv - 1.0;
    float r2 = dot(p, p);

    float3 ray;
    float2 cloudUV;
    if (r2 <= 1.0)
    {
        float inv = 1.0 / (1.0 + r2);
        ray = float3(2.0 * p.x * inv, (1.0 - r2) * inv, 2.0 * p.y * inv);
        cloudUV = uv;
    }
    else
    {
        // Pad outside the stereographic unit disk with horizon radiance so coarse mips
        // never bleed dark texels across the horizon ring.
        float2 dirXZ = p * rsqrt(r2);
        ray = normalize(float3(dirXZ.x, 0.008, dirXZ.y));
        cloudUV = 0.5 + 0.495 * dirXZ;
    }

    float3 sky = SkyRadiance(ray, true, Sun, Eye.y);
    if (Simulation.z > 0.0)
    {
        float4 cloud = CloudReflection.SampleLevel(CloudClamp, cloudUV, 0);
        sky = sky * cloud.a + cloud.rgb;
    }

    float4 value = float4(max(sky, 0.0), 1.0);
    Patch[lane] = value;
    SkyEnvMip0[tid.xy] = value;

    GroupMemoryBarrierWithGroupSync();
    if (all((tid.xy & 1u) == 0u))
    {
        value = AverageQuad(lane, 1u);
        Patch[lane] = value;
        SkyEnvMip1[tid.xy >> 1] = value;
    }

    GroupMemoryBarrierWithGroupSync();
    if (all((tid.xy & 3u) == 0u))
    {
        value = AverageQuad(lane, 2u);
        Patch[lane] = value;
        SkyEnvMip2[tid.xy >> 2] = value;
    }

    GroupMemoryBarrierWithGroupSync();
    if (lane == 0u)
    {
        value = AverageQuad(0u, 4u);
        SkyEnvMip3[tid.xy >> 3] = value;
        SkyEnvSeed[tid.xy >> 3] = value;
    }
}
