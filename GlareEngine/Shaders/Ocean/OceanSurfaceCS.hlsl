#include "OceanCommon.hlsli"

Texture2D<float4> Displacement : register(t0);
Texture2D<float4> PreviousSurface : register(t1);
RWTexture2D<float4> Surface : register(u0);
RWTexture2D<float4> SurfaceMip1 : register(u1);
RWTexture2D<float4> SurfaceMip2 : register(u2);
RWTexture2D<float4> SurfaceMip3 : register(u3);

groupshared float4 Patch[64];

float3 ReadDisplacement(int2 p)
{
    return Displacement[p & int(OceanResolution - 1)].xyz;
}

float4 AverageQuad(uint lane, uint stride)
{
    return 0.25 * (Patch[lane] + Patch[lane + stride]
        + Patch[lane + 8 * stride] + Patch[lane + 9 * stride]);
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
    int2 p = int2(tid.xy);
    float scale = (0.5 * OceanResolution) / Lengths[(uint)Simulation.z];
    float3 dx = (ReadDisplacement(p + int2(1, 0)) - ReadDisplacement(p - int2(1, 0))) * scale;
    float3 dz = (ReadDisplacement(p + int2(0, 1)) - ReadDisplacement(p - int2(0, 1))) * scale;
    dx.x += 1.0;
    dz.z += 1.0;

    // The vertical component is the horizontal displacement Jacobian.
    // Clamp its inverse near folding crests to keep the slope finite.
    float3 normal = cross(dz, dx);
    float2 slope = -normal.xz / max(0.15, normal.y);
    float compression = saturate(1.0 - normal.y);
    // Short waves carry less persistent foam than a plunging swell.
    float threshold = Waves.y + 0.012 * Simulation.z;
    float foam = smoothstep(threshold, threshold + 0.11, compression) * smoothstep(2.0, 10.0, Wind.z);
    if (Simulation.w == 0.0)
        foam = max(foam, PreviousSurface[p].z * exp(-Waves.z * (1.0 + 0.32 * Simulation.z) * Simulation.y));

    Patch[lane] = float4(slope, foam, compression);
    Surface[p] = Patch[lane];

    // Each reduction writes its own top-left sample in place.
    GroupMemoryBarrierWithGroupSync();
    if (all((p & 1) == 0))
    {
        Patch[lane] = AverageQuad(lane, 1);
        SurfaceMip1[p >> 1] = Patch[lane];
    }
    GroupMemoryBarrierWithGroupSync();
    if (all((p & 3) == 0))
    {
        Patch[lane] = AverageQuad(lane, 2);
        SurfaceMip2[p >> 2] = Patch[lane];
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane == 0)
        SurfaceMip3[p >> 3] = AverageQuad(0, 4);
}
