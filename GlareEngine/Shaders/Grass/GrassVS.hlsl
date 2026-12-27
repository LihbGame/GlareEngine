#include "GrassCommon.hlsli"

StructuredBuffer<GrassBladeInstance> gBladeInstances : register(t0, space2);

struct GrassVSOut
{
    float4 PosH           : SV_POSITION;
    float3 PosW           : POSITION0;
    float3 NormalW        : NORMAL;
    float3 TerrainNormalW : NORMAL1;
    float3 TangentW       : TANGENT;
    float2 BladeUV        : TEXCOORD0; // x = side [-1..1], y = height t [0..1]
    float4 BladeAttrs     : TEXCOORD1; // x = AO, y = Dryness, z = ClumpHash, w = GustIntensity
    float3 CurPosition    : TEXCOORD2;
    float3 PrePosition    : TEXCOORD3;
    float  DistToEye      : TEXCOORD4;
};

GrassVSOut main(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID)
{
    uint maxInstances = (gDrawLODLevel == 0u) ? gMaxInstancesLOD0
                      : ((gDrawLODLevel == 1u) ? gMaxInstancesLOD1 : gMaxInstancesLOD2);
    if (instanceID >= maxInstances)
    {
        GrassVSOut emptyOut = (GrassVSOut)0;
        emptyOut.PosH = float4(0.0f, 0.0f, -2.0f, 1.0f);
        return emptyOut;
    }

    GrassBladeInstance inst = gBladeInstances[instanceID];

    uint segs = max(gDrawSegmentsPerBlade, 1u);
    uint tipVertexID = segs * 2u;

    float t;
    float side;
    if (vertexID >= tipVertexID)
    {
        t = 1.0f;
        side = 0.0f;
    }
    else
    {
        uint row = vertexID >> 1u;
        t = (float)row / (float)segs;
        side = ((vertexID & 1u) != 0u) ? 1.0f : -1.0f;
    }

    // Current-frame Bezier blade vertex with view-space edge thickening
    GrassVertexEval curV = EvaluateGrassBladeVertex(
        inst, t, side, gWindTime, gEyePosW, true, 1.0f);

    // Previous-frame Bezier blade vertex (for exact TAA / FSR / DLSS motion vectors)
    GrassVertexEval preV = EvaluateGrassBladeVertex(
        inst, t, side, gPrevWindTime, gPrevEyePosW, true, 1.0f);

    GrassVSOut vout;
    vout.PosW = curV.PosW;
    vout.PosH = mul(float4(curV.PosW, 1.0f), gViewProj);
    vout.NormalW = curV.NormalW;
    vout.TerrainNormalW = inst.TerrainNormal;
    vout.TangentW = curV.TangentW;
    vout.BladeUV = float2(side, t);
    vout.BladeAttrs = float4(inst.AO, inst.Dryness, inst.ClumpHash, curV.GustIntensity);

    vout.CurPosition = vout.PosH.xyw;
    float4 prePosH = mul(float4(preV.PosW, 1.0f), gPreViewProjMatrix);
    vout.PrePosition = prePosH.xyw;
    vout.DistToEye = distance(curV.PosW, gEyePosW);

    return vout;
}
