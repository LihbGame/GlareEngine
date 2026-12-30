#include "OceanCommon.hlsli"

cbuffer LakeConstants : register(b1)
{
    float4 LakePlane;   // x = waterLevel, y = refractionStrength, z = causticsStrength, w = ssrStrength
    float4 LakeShore;   // x = shoreFoamStrength, y = shoreFoamWidth, z = wetBandHeight, w = reverseZ
    float4 LakeScreen;  // xy = invRenderTargetSize, z = nearZ, w = farZ
    float4 LakeOptics;  // rgb = water scatter tint, w = waveDampDepth
};

Texture2D<float4> Displacement[3] : register(t0);
SamplerState OceanSampler : register(s0);

OceanVertex main(uint id : SV_VertexID)
{
    uint sectors = (uint)Grid.x;
    float ring = float(id / sectors) / Grid.y;
    float angle = (id % sectors) * (6.28318530718 / Grid.x);
    float2 radial;
    sincos(angle, radial.x, radial.y);

    // Logarithmic radial grid centered under the camera at the lake surface level.
    float radius = 3.0 * (exp2(ring * log2(1.0 + Grid.z / 3.0)) - 1.0);
    float2 baseXZ = Eye.xz + radial * radius;
    float3 world = float3(baseXZ.x, LakePlane.x, baseXZ.y);
    [unroll]
    for (uint c = 0; c < 3; ++c)
    {
        float3 d = Displacement[c].SampleLevel(OceanSampler, OceanUV(baseXZ, c), 0).xyz;
        d.xz = ToWorldXZ(d.xz, c);
        world += d * (1.0 - smoothstep(0.65, 2.0, radius / Lengths[c]));
    }

    OceanVertex output;
    output.curClip = mul(float4(world, 1.0), ViewProj);
    output.prevClip = mul(float4(world, 1.0), PrevViewProj);
    output.position = output.curClip;
    output.world = world;
    output.baseXZ = baseXZ;
    return output;
}
