#ifndef OCEAN_ATMOSPHERE_HLSLI
#define OCEAN_ATMOSPHERE_HLSLI

#include "OceanCommon.hlsli"

// Hash the four corners together. No wrapping noise tile is needed for clouds or foam.
float OceanNoise(float2 p)
{
    uint2 cell = asuint(int2(floor(p)));
    uint4 h = (cell.x + uint4(0, 1, 0, 1)) * 0x8da6b343u
            ^ (cell.y + uint4(0, 0, 1, 1)) * 0xd8163841u;
    h = (h ^ (h >> 16)) * 0x7feb352du;
    h = (h ^ (h >> 15)) * 0x846ca68bu;
    float4 corners = float4(h >> 8) * (1.0 / 16777216.0);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float2 rows = lerp(corners.xz, corners.yw, f.x);
    return lerp(rows.x, rows.y, f.y);
}

float3 SunTint()
{
    return lerp(float3(1.0, 0.57, 0.29), float3(1.0, 0.96, 0.87), smoothstep(0.0, 0.42, Sun.y));
}

float3 HorizonRadiance(float sunCos)
{
    float forwardScatter = exp2(6.0 * (sunCos - 1.0));
    return float3(0.40, 0.57, 0.73) + SunTint() * (0.44 * forwardScatter * Sun.w);
}

float CloudLayer(float2 p, bool coarse)
{
    const float2x2 octave = float2x2(1.63, -1.25, 1.25, 1.63);
    float coverage = 0.53 * OceanNoise(p);
    p = mul(octave, p);
    coverage += 0.25 * OceanNoise(p);
    if (coarse)
        return coverage + 0.11;
    p = mul(octave, p);
    coverage += 0.125 * OceanNoise(p);
    p = mul(octave, p);
    coverage += 0.063 * OceanNoise(p);
    return coverage + 0.032 * OceanNoise(mul(octave, p));
}

// The water and the sky use the same environment. The sun disc is integrated
// separately by the water BRDF, so the reflection omits that high-frequency term.
float3 SkyRadiance(float3 ray, bool reflection)
{
    float sunCos = clamp(dot(ray, Sun.xyz), -1.0, 1.0);
    float3 sunlight = SunTint() * Sun.w;
    float horizon = exp2(-7.0 * saturate(ray.y));
    float3 sky = lerp(float3(0.025, 0.125, 0.365), HorizonRadiance(sunCos), horizon);
    float halo = 0.22 * exp2(16.0 * (sunCos - 1.0)) + 0.32 * exp2(181.0 * (sunCos - 1.0));
    sky += sunlight * halo;
    if (ray.y <= 0.0)
        return sky;

    // A curved cloud deck avoids an infinite projection at the horizon.
    float2 drift = Wind.xy * (Simulation.x * Wind.z);
    float2 p = (Eye.xz - drift) / 1300.0 + ray.xz * rsqrt(ray.y * ray.y + 0.0036);
    float density = CloudLayer(p, reflection);
    float cloud = smoothstep(0.485, 0.685, density) * smoothstep(0.01, 0.14, ray.y);
    float lighting = 0.46;
    if (!reflection)
    {
        float shade = CloudLayer(p + 0.095 * Sun.xz, true);
        lighting = saturate(0.47 + 3.7 * (density - shade));
    }
    float3 cloudColor = float3(0.33, 0.42, 0.55) + sunlight * (0.12 + 0.62 * lighting + halo);
    sky = lerp(sky, cloudColor, cloud);
    if (!reflection)
    {
        float disc = smoothstep(0.999983, 0.999994, sunCos);
        sky += sunlight * (disc * 18.0 + 0.72 * exp2(3600.0 * (sunCos - 1.0))) * (1.0 - 0.9 * cloud);
    }
    return sky;
}

#endif
