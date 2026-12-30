#include "OceanCommon.hlsli"

Texture2D<float4> Displacement : register(t0);
Texture2D<float4> PreviousSurface : register(t1);
RWTexture2D<float4> Surface : register(u0);
RWTexture2D<float4> SurfaceMip1 : register(u1);
RWTexture2D<float4> SurfaceMip2 : register(u2);
RWTexture2D<float4> SurfaceMip3 : register(u3);
RWTexture2D<float4> Moments : register(u4);
RWTexture2D<float4> MomentsMip1 : register(u5);
RWTexture2D<float4> MomentsMip2 : register(u6);
RWTexture2D<float4> MomentsMip3 : register(u7);
RWTexture2D<float4> SurfaceSeed : register(u8);
RWTexture2D<float4> MomentsSeed : register(u9);

groupshared float4 PatchSurf[64];
groupshared float4 PatchMom[64];

float3 ReadDisplacement(int2 p)
{
    return Displacement[p & int(OceanResolution - 1)].xyz;
}

float4 AverageQuadSurf(uint lane, uint stride)
{
    return 0.25 * (PatchSurf[lane] + PatchSurf[lane + stride]
        + PatchSurf[lane + 8 * stride] + PatchSurf[lane + 9 * stride]);
}

float4 AverageQuadMom(uint lane, uint stride)
{
    return 0.25 * (PatchMom[lane] + PatchMom[lane + stride]
        + PatchMom[lane + 8 * stride] + PatchMom[lane + 9 * stride]);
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
    float2 slope = clamp(-normal.xz / max(0.15, normal.y), -6.0, 6.0);
    float compression = saturate(1.0 - normal.y);
    // Short waves carry less persistent foam than a plunging swell.
    float threshold = Waves.y + 0.012 * Simulation.z;
    float foam = smoothstep(threshold, threshold + 0.11, compression) * smoothstep(2.0, 10.0, Wind.z);
    if (Simulation.w == 0.0)
        foam = max(foam, PreviousSurface[p].z * exp(-Waves.z * (1.0 + 0.32 * Simulation.z) * Simulation.y));

    PatchSurf[lane] = float4(slope, foam, compression);
    PatchMom[lane] = float4(slope.x * slope.x, slope.y * slope.y, slope.x * slope.y, 0.0);
    Surface[p] = PatchSurf[lane];
    Moments[p] = PatchMom[lane];

    // Each reduction writes its own top-left sample in place.
    GroupMemoryBarrierWithGroupSync();
    if (all((p & 1) == 0))
    {
        PatchSurf[lane] = AverageQuadSurf(lane, 1);
        PatchMom[lane] = AverageQuadMom(lane, 1);
        SurfaceMip1[p >> 1] = PatchSurf[lane];
        MomentsMip1[p >> 1] = PatchMom[lane];
    }
    GroupMemoryBarrierWithGroupSync();
    if (all((p & 3) == 0))
    {
        PatchSurf[lane] = AverageQuadSurf(lane, 2);
        PatchMom[lane] = AverageQuadMom(lane, 2);
        SurfaceMip2[p >> 2] = PatchSurf[lane];
        MomentsMip2[p >> 2] = PatchMom[lane];
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane == 0)
    {
        float4 surf3 = AverageQuadSurf(0, 4);
        float4 mom3 = AverageQuadMom(0, 4);
        SurfaceMip3[p >> 3] = surf3;
        MomentsMip3[p >> 3] = mom3;
        SurfaceSeed[p >> 3] = surf3;
        MomentsSeed[p >> 3] = mom3;
    }
}
