#include "OceanAtmosphere.hlsli"

cbuffer LakeConstants : register(b1)
{
    float4 LakePlane;   // x = waterLevel, y = refractionStrength, z = causticsStrength, w = ssrStrength
    float4 LakeShore;   // x = shoreFoamStrength, y = shoreFoamWidth, z = wetBandHeight, w = reverseZ
    float4 LakeScreen;  // xy = invRenderTargetSize, z = nearZ, w = farZ
    float4 LakeOptics;  // rgb = water scatter tint, w = waveDampDepth
};

Texture2D<float4> Displacement[3] : register(t0);
Texture2D<float4> CloudReflection : register(t8);
SamplerState OceanSampler : register(s0);
SamplerState LinearClamp : register(s1);

float3 LakeAmbientSample(float3 ray)
{
    float3 sky = SampleSkyView(ray);
    if (Simulation.z > 0.0)
    {
        float2 uv = 0.5 + 0.5 * ray.xz / (1.0 + ray.y);
        float4 cloud = CloudReflection.SampleLevel(LinearClamp, uv, 0);
        cloud.rgb /= 1.0 + 0.12 * max(cloud.r, max(cloud.g, cloud.b));
        sky = sky * cloud.a + cloud.rgb;
    }
    return sky;
}

// The five diffuse samples are shared by all lake pixels. Keep the ring fixed
// in world space as the primary light moves between sun and moon.
float3 LakeSkyAmbient()
{
    const float y = 0.22;
    const float r = sqrt(1.0 - y * y);
    float3 ring = LakeAmbientSample(float3(r, y, 0.0)) + LakeAmbientSample(float3(-r, y, 0.0))
                + LakeAmbientSample(float3(0.0, y, r)) + LakeAmbientSample(float3(0.0, y, -r));
    return 0.34 * LakeAmbientSample(float3(0.0, 1.0, 0.0)) + 0.165 * ring;
}

OceanVertex main(uint id : SV_VertexID, out nointerpolation float3 skyAmbient : TEXCOORD4)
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

    skyAmbient = LakeSkyAmbient();
    OceanVertex output;
    output.curClip = mul(float4(world, 1.0), ViewProj);
    output.prevClip = mul(float4(world, 1.0), PrevViewProj);
    output.position = output.curClip;
    output.world = world;
    output.baseXZ = baseXZ;
    return output;
}
