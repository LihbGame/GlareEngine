#include "OceanCommon.hlsli"

Texture2D<float4> Displacement[3] : register(t0);
Texture2D<float4> PrevDisplacement[3] : register(t9);
SamplerState OceanSampler : register(s0);

OceanVertex main(uint id : SV_VertexID)
{
    uint sectors = (uint)Grid.x;
    float ring = float(id / sectors) / Grid.y;
    float angle = (id % sectors) * (6.28318530718 / Grid.x);
    float2 radial;
    sincos(angle, radial.x, radial.y);

    // Logarithmic spacing concentrates geometry around the observer.
    float radius = 4.0 * (exp2(ring * log2(1.0 + Grid.z / 4.0)) - 1.0);
    float2 baseXZ = Eye.xz + radial * radius;
    float3 world = float3(baseXZ.x, 0.0, baseXZ.y);
    float3 prevWorld = world;
    [unroll]
    for (uint c = 0; c < 3; ++c)
    {
        float2 uv = OceanUV(baseXZ, c);
        float fade = 1.0 - smoothstep(0.70, 2.2, radius / Lengths[c]);

        float3 d = Displacement[c].SampleLevel(OceanSampler, uv, 0).xyz;
        d.xz = ToWorldXZ(d.xz, c);
        world += d * fade;

        float3 dPrev = PrevDisplacement[c].SampleLevel(OceanSampler, uv, 0).xyz;
        dPrev.xz = ToWorldXZ(dPrev.xz, c);
        prevWorld += dPrev * fade;
    }

    OceanVertex output;
    output.curClip = mul(float4(world, 1.0), ViewProj);
    output.prevClip = mul(float4(prevWorld, 1.0), PrevViewProj);
    output.position = output.curClip;
    output.world = world;
    output.baseXZ = baseXZ;
    return output;
}
