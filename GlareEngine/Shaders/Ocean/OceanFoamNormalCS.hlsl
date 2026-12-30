#include "OceanCommon.hlsli"

// Derives a 1024x1024 seamless tangent-space normal & cavity AO map from FoamAtlas mip 0:
//   RG: tangent-space normal XY (signed [-1, 1])
//   B:  micro-cavity ambient occlusion [0..1]
//   A:  crisp bubble specular crown mask [0..1]
Texture2D<float4> FoamAtlas : register(t0);
RWTexture2D<float4> FoamNormalMip0 : register(u0);
RWTexture2D<float4> FoamNormalMip1 : register(u1);
RWTexture2D<float4> FoamNormalMip2 : register(u2);
RWTexture2D<float4> FoamNormalMip3 : register(u3);
RWTexture2D<float4> FoamNormalSeed : register(u4);

groupshared float4 Patch[64];

float4 AverageQuad(uint lane, uint stride)
{
    return 0.25 * (Patch[lane] + Patch[lane + stride]
        + Patch[lane + 8u * stride] + Patch[lane + 9u * stride]);
}

float SampleHeight(int2 p)
{
    int mask = int(OceanFoamAtlasResolution - 1u);
    float4 s = FoamAtlas[p & mask];
    return s.a * 0.80 + s.b * 0.20;
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
    int2 p = int2(tid.xy);

    // 3x3 Scharr gradient for clean, alias-free tangent-space bubble and web normals.
    float hTL = SampleHeight(p + int2(-1, -1));
    float hT  = SampleHeight(p + int2( 0, -1));
    float hTR = SampleHeight(p + int2( 1, -1));
    float hL  = SampleHeight(p + int2(-1,  0));
    float hC  = SampleHeight(p);
    float hR  = SampleHeight(p + int2( 1,  0));
    float hBL = SampleHeight(p + int2(-1,  1));
    float hB  = SampleHeight(p + int2( 0,  1));
    float hBR = SampleHeight(p + int2( 1,  1));

    float gx = (3.0 * (hTR - hTL) + 10.0 * (hR - hL) + 3.0 * (hBR - hBL)) / 32.0;
    float gy = (3.0 * (hBL - hTL) + 10.0 * (hB - hT) + 3.0 * (hBR - hTR)) / 32.0;

    float normalStrength = 5.8;
    float3 n = normalize(float3(-gx * normalStrength, -gy * normalStrength, 1.0));

    // Multi-radius cavity AO: deeper sculpting in bubble crevices and sunken web collars.
    float avgNear = (hTL + hT + hTR + hL + hR + hBL + hB + hBR) * 0.125;
    float avgFar = 0.25 * (SampleHeight(p + int2(-4, 0)) + SampleHeight(p + int2(4, 0))
                         + SampleHeight(p + int2(0, -4)) + SampleHeight(p + int2(0, 4)));
    float cavity = saturate(0.64 + (hC - 0.50 * avgNear - 0.50 * avgFar) * 3.1 + hC * 0.28);

    // Bubble crown mask highlights convex bubble tops for crisp wet micro-glints.
    float crown = saturate((hC - avgNear) * 5.8 + hC * 0.48);

    float4 value = float4(n.x, n.y, cavity, crown);
    Patch[lane] = value;
    FoamNormalMip0[tid.xy] = value;

    GroupMemoryBarrierWithGroupSync();
    if (all((tid.xy & 1u) == 0u))
    {
        value = AverageQuad(lane, 1u);
        Patch[lane] = value;
        FoamNormalMip1[tid.xy >> 1] = value;
    }

    GroupMemoryBarrierWithGroupSync();
    if (all((tid.xy & 3u) == 0u))
    {
        value = AverageQuad(lane, 2u);
        Patch[lane] = value;
        FoamNormalMip2[tid.xy >> 2] = value;
    }

    GroupMemoryBarrierWithGroupSync();
    if (lane == 0u)
    {
        value = AverageQuad(0u, 4u);
        FoamNormalMip3[tid.xy >> 3] = value;
        FoamNormalSeed[tid.xy >> 3] = value;
    }
}
