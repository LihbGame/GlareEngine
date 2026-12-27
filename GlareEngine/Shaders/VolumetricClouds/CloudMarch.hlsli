#ifndef VOLUMETRIC_CLOUD_MARCH_HLSLI
#define VOLUMETRIC_CLOUD_MARCH_HLSLI

#include "CloudCommon.hlsli"
#include "CloudDensity.hlsli"

static const float PlanetRadius = EarthKm * 1000.0;
static const float TraceLimit = 85000.0;

// Factor the difference of squares to keep the shell stable near sea level.
float2 SphereInterval(float altitude, float rayY, float radiusOffset)
{
    float b = (PlanetRadius + altitude) * rayY;
    float c = (altitude - radiusOffset) * (2.0 * PlanetRadius + altitude + radiusOffset);
    float d = b * b - c;
    if (d < 0.0)
        return float2(1e9, -1e9);
    float q = -b - (b < 0.0 ? -1.0 : 1.0) * sqrt(d);
    float r = abs(q) > 0.0001 ? c / q : 0.0;
    return float2(min(q, r), max(q, r));
}

// Trace the nearest continuous part of the shell. The ground covers downward
// rays below the layer, including the far side of the planet.
float2 CloudInterval(float altitude, float rayY)
{
    float2 outer = SphereInterval(altitude, rayY, CloudShape.z + CloudShape.w);
    float2 inner = SphereInterval(altitude, rayY, CloudShape.z);
    float start = max(0.0, outer.x);
    float end = min(TraceLimit, outer.y);
    if (altitude < CloudShape.z)
        start = inner.y;
    else if (inner.x >= 0.0)
        end = min(end, inner.x);
    return float2(start, end);
}

float CloudHeight(float3 p)
{
    float2 delta = p.xz - Eye.xz;
    float altitude = p.y + dot(delta, delta) * (0.5 / PlanetRadius);
    return (altitude - CloudShape.z) / CloudShape.w;
}

float CloudExtinction(float3 p, float h, float detail, out float rain)
{
    float density = CloudDensity(p, h, detail, rain);
    return density * (0.010 * CloudShape.y) * (1.0 + rain * 0.85);
}

// Concentrate light samples near the scattering event. Widen the cone as
// the segments grow to approximate the penumbra from surrounding condensate.
float SunOpticalDepth(float3 p, float h, bool reflection)
{
    const float3 cone[6] = {
        float3(0.38, -0.12, 0.81), float3(-0.67, 0.34, -0.48),
        float3(0.05, 0.86, -0.41), float3(0.92, 0.14, 0.22),
        float3(-0.72, -0.43, 0.54), float3(0.35, -0.88, -0.09)
    };
    int count = reflection ? 4 : 8;
    float span = min(5400.0, (1.0 - h) * CloudShape.w / max(0.05, Sun.y));
    float depth = 0.0;
    float last = 0.0;
    [loop]
    for (int i = 0; i < count; ++i)
    {
        float f = (i + 1.0) / count;
        float next = span * f * f;
        float t = 0.5 * (last + next);
        float3 samplePos = p + t * (Sun.xyz + cone[i % 6] * 0.055);
        float rain;
        float sampleH = CloudHeight(samplePos);
        if (sampleH >= 1.0)
            break;
        float detail = (!reflection && i < 2) ? 1.0 : 0.0;
        depth += CloudExtinction(samplePos, sampleH, detail, rain) * (next - last);
        if (depth > 14.0)
            break;
        last = next;
    }
    return depth;
}

// HG normalized to unit mean. The disk itself stays in the full-res sky pass.
float PhaseHG(float mu, float g)
{
    float d = 1.0 + g * g - 2.0 * g * mu;
    return (1.0 - g * g) * rsqrt(d) / d;
}

float3 CloudLighting(float h, float rain, float tau, float mu, float3 phases)
{
    // Successive scattering orders lose directionality and see a lower
    // effective optical depth. Keep the extinction of the view ray unchanged.
    float3 orders = exp(-tau * float3(1.0, 0.36, 0.13));
    float powder = 1.0 - exp(-2.0 * tau);
    float edge = lerp(0.54 + 0.74 * powder, 1.0, smoothstep(-0.2, 0.8, mu));
    float direct = dot(orders, phases) * edge;
    float skyAccess = smoothstep(0.0, 0.85, h);
    float3 ambient = lerp(float3(0.115, 0.156, 0.224), float3(0.46, 0.61, 0.82), skyAccess);
    ambient += float3(0.022, 0.052, 0.064) * (1.0 - h) * Sun.y;
    float altitudeKm = (CloudShape.z + h * CloudShape.w) * 0.001;
    float3 sunT = SunTransmittance(exp(-altitudeKm / ScaleHeight), max(0.0, Sun.y));
    float3 sunlight = sunT * Sun.w * (0.56 + 0.36 * Sun.y);
    return (ambient * (0.28 + 0.72 * saturate(Sun.w)) + sunlight * direct) * (1.0 - 0.39 * rain);
}

// RGB is integrated radiance and A is remaining transmittance. The first
// moment of the visibility weights is used for aerial perspective and motion.
float4 TraceCloud(float3 ray, float jitter, bool reflection, out float distance, float maxDistance = TraceLimit)
{
    float2 interval = CloudInterval(Eye.y, ray.y);
    float span = min(interval.y, maxDistance) - interval.x;
    distance = 0.0;
    if (span <= 0.0 || CloudShape.x == 0.0 || CloudShape.y == 0.0)
        return float4(0, 0, 0, 1);

    float mu = clamp(dot(ray, Sun.xyz), -1.0, 1.0);
    float3 phases = float3(0.53 * PhaseHG(mu, 0.55) + 0.47 * PhaseHG(mu, -0.25),
                           0.47 * PhaseHG(mu, 0.24), 0.23 * PhaseHG(mu, 0.09));
    float budget = reflection ? 44.0 : CloudControl.z;
    // Short rays ending on nearby geometry need fewer steps when flying in cloud.
    float count = budget * lerp(0.57, 1.0, saturate(span / 13000.0));
    int steps = max(4, int(count * saturate(span / 1200.0)));
    float4 cloud = float4(0, 0, 0, 1);
    float start = interval.x;
    [loop]
    for (int i = 0; i < steps; ++i)
    {
        float f = (i + 1.0) / steps;
        float end = interval.x + span * f * (0.63 + 0.37 * f);
        float dt = end - start;
        float t = start + jitter * dt;
        start = end;
        float3 p = Eye.xyz + t * ray;
        float h = saturate(CloudHeight(p));
        float rain;
        float detail = reflection ? 0.0 : 1.0 - smoothstep(20000.0, 42000.0, t);
        float opticalDepth = CloudExtinction(p, h, detail, rain) * dt;
        if (opticalDepth < 0.0001)
            continue;
        float tau = SunOpticalDepth(p, h, reflection);
        float transmittance = exp(-opticalDepth);
        float weight = cloud.a * (1.0 - transmittance);
        cloud.rgb += weight * CloudLighting(h, rain, tau, mu, phases);
        distance += weight * t;
        cloud.a *= transmittance;
        if (cloud.a < 0.004)
            break;
    }
    distance /= max(1e-5, 1.0 - cloud.a);
    if (distance > 0.0)
    {
        float3 transmission;
        float pathKm = distance * 0.001 * Simulation.w;
        float3 air = IntegrateAir(ray.y, mu, max(0.0, Eye.y * 0.001), pathKm, Sun,
                                  reflection ? 4 : 8, transmission);
        cloud.rgb = cloud.rgb * transmission + air * (1.0 - cloud.a);
    }
    return lerp(cloud, float4(0, 0, 0, 1), smoothstep(55000.0, TraceLimit, distance));
}

#endif
