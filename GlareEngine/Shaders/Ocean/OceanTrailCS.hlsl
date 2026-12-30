#include "OceanCommon.hlsli"

Texture2D<float4> Swell : register(t0);
Texture2D<float4> Chop : register(t1);
Texture2D<float4> Ripples : register(t2);
Texture2D<float2> PreviousTrail : register(t3);
SamplerState WaveSampler : register(s0);
SamplerState TrailSampler : register(s1);
RWTexture2D<float2> Trail : register(u0);

// Transport coverage and coverage-weighted age together so empty neighbors
// dilute the foam without making the surviving bubbles younger.
float2 Transport(float2 uv, float dt)
{
    float2 center = PreviousTrail.SampleLevel(TrailSampler, uv, 0);
    float2 neighbors = PreviousTrail.SampleLevel(TrailSampler, uv, 0, int2(-1, 0))
                     + PreviousTrail.SampleLevel(TrailSampler, uv, 0, int2(1, 0))
                     + PreviousTrail.SampleLevel(TrailSampler, uv, 0, int2(0, -1))
                     + PreviousTrail.SampleLevel(TrailSampler, uv, 0, int2(0, 1));
    // Bound the explicit diffusion step while preserving crisp near-surface foam edges.
    float mixWeight = min(0.20, 0.0042 * dt / (OceanTrailSpacing * OceanTrailSpacing));
    return center + mixWeight * (neighbors - 4.0 * center);
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    float dt = Simulation.y;
    if (dt == 0.0)
    {
        Trail[tid.xy] = Simulation.w == 0.0 ? PreviousTrail[tid.xy] : 0.0;
        return;
    }
    float2 uv = (tid.xy + 0.5) / OceanTrailResolution;
    float2 p = TrailCenter.xy + (uv - 0.5) * TrailExtent;
    float4 swell = Swell.SampleLevel(WaveSampler, OceanUV(p, 0), 0);
    float4 chop = Chop.SampleLevel(WaveSampler, OceanUV(p, 1), 0);
    float ripple = Ripples.SampleLevel(WaveSampler, OceanUV(p, 2), 0).w;
    float source = BreakingFoam(swell.w + chop.w + ripple);

    float2 history = 0.0;
    if (Simulation.w == 0.0)
    {
        // The mesh already follows orbital displacement. Add only relative drift
        // and a small shear along the local wave contours in material space.
        float2 slope = swell.xy + ToWorldXZ(chop.xy, 1);
        float2 velocity = FoamDrift() + 0.52 * float2(-slope.y, slope.x);
        float2 backUV = uv + (TrailCenter.xy - TrailCenter.zw - velocity * dt) / TrailExtent;
        history = Transport(backUV, dt);
    }

    float age = history.y / max(history.x, 1e-5);
    // Keep active breaking crests densely packed while draining older wakes swiftly and cleanly.
    float decay = Waves.z * lerp(0.78, 2.25, smoothstep(0.15, 1.15, age));
    history *= exp(-decay * dt);
    history.y += dt * history.x;

    // Strong fresh air entrainment concentrates foam heavily right along breaking wave lips.
    float turnover = 1.0 - exp(-8.5 * source * source * dt);
    float2 foam = lerp(history, float2(1.0, 0.0), turnover);
    Trail[tid.xy] = foam.x > 0.0001 ? foam : 0.0;
}
