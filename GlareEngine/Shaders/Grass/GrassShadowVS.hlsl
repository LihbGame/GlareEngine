#include "GrassCommon.hlsli"

StructuredBuffer<GrassBladeInstance> gBladeInstances : register(t0, space2);

struct GrassShadowVSOut
{
    float4 PosH : SV_POSITION;
};

GrassShadowVSOut main(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID)
{
    uint maxInstances = (gDrawLODLevel == 0u) ? gMaxInstancesLOD0
                      : ((gDrawLODLevel == 1u) ? gMaxInstancesLOD1 : gMaxInstancesLOD2);
    if (instanceID >= maxInstances)
    {
        GrassShadowVSOut emptyOut;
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

    // Wind-synced shadow blade (no camera edge-thickening, optional slight width boost for stable shadows)
    GrassVertexEval v = EvaluateGrassBladeVertex(
        inst, t, side, gWindTime, gEyePosW, false, max(gShadowWidthScale, 0.5f));

    GrassShadowVSOut vout;
    vout.PosH = mul(float4(v.PosW, 1.0f), gGrassShadowViewProj);
    return vout;
}
