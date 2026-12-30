// Reduces a 128x128 mip-3 seed down to 64, 32, 16, 8, 4, 2, and 1 in a single threadgroup.
Texture2D<float4> SrcMip3 : register(t0);
RWTexture2D<float4> DstMip4 : register(u0);
RWTexture2D<float4> DstMip5 : register(u1);
RWTexture2D<float4> DstMip6 : register(u2);
RWTexture2D<float4> DstMip7 : register(u3);
RWTexture2D<float4> DstMip8 : register(u4);
RWTexture2D<float4> DstMip9 : register(u5);
RWTexture2D<float4> DstMip10 : register(u6);

groupshared float4 Tile[32 * 32];

float4 ReduceTile(uint idx, uint stride)
{
    return 0.25 * (Tile[idx] + Tile[idx + stride]
        + Tile[idx + 32u * stride] + Tile[idx + 33u * stride]);
}

float4 Box2x2(int2 base)
{
    return 0.25 * (SrcMip3[base] + SrcMip3[base + int2(1, 0)]
        + SrcMip3[base + int2(0, 1)] + SrcMip3[base + int2(1, 1)]);
}

[numthreads(32, 32, 1)]
void main(uint2 gtid : SV_GroupThreadID)
{
    uint idx = gtid.y * 32u + gtid.x;
    int2 b = int2(gtid) * 4;

    float4 q00 = Box2x2(b + int2(0, 0));
    float4 q10 = Box2x2(b + int2(2, 0));
    float4 q01 = Box2x2(b + int2(0, 2));
    float4 q11 = Box2x2(b + int2(2, 2));

    uint2 dst64 = gtid * 2u;
    DstMip4[dst64 + uint2(0u, 0u)] = q00;
    DstMip4[dst64 + uint2(1u, 0u)] = q10;
    DstMip4[dst64 + uint2(0u, 1u)] = q01;
    DstMip4[dst64 + uint2(1u, 1u)] = q11;

    float4 v = 0.25 * (q00 + q10 + q01 + q11);
    Tile[idx] = v;
    DstMip5[gtid] = v;

    GroupMemoryBarrierWithGroupSync();
    if (all((gtid & 1u) == 0u))
    {
        v = ReduceTile(idx, 1u);
        Tile[idx] = v;
        DstMip6[gtid >> 1] = v;
    }

    GroupMemoryBarrierWithGroupSync();
    if (all((gtid & 3u) == 0u))
    {
        v = ReduceTile(idx, 2u);
        Tile[idx] = v;
        DstMip7[gtid >> 2] = v;
    }

    GroupMemoryBarrierWithGroupSync();
    if (all((gtid & 7u) == 0u))
    {
        v = ReduceTile(idx, 4u);
        Tile[idx] = v;
        DstMip8[gtid >> 3] = v;
    }

    GroupMemoryBarrierWithGroupSync();
    if (all((gtid & 15u) == 0u))
    {
        v = ReduceTile(idx, 8u);
        Tile[idx] = v;
        DstMip9[gtid >> 4] = v;
    }

    GroupMemoryBarrierWithGroupSync();
    if (idx == 0u)
    {
        DstMip10[uint2(0, 0)] = ReduceTile(0u, 16u);
    }
}
