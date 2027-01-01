#ifndef ATMOSPHERE_MEDIUM_HLSLI
#define ATMOSPHERE_MEDIUM_HLSLI
#include "AtmosphereCommon.hlsli"

struct Medium
{
    float3 Rayleigh;
    float Mie;
    float3 Extinction;
};

Medium SampleMedium(float h)
{
    Medium m;
    float2 density = exp(-max(h, 0.0) / float2(8.0, 1.2));
    m.Rayleigh = density.x * float3(0.005802, 0.013558, 0.033100);
    m.Mie = density.y * 0.003996;
    float ozone = saturate(1.0 - abs(h - 25.0) / 15.0);
    m.Extinction = m.Rayleigh + 0.004440 * density.y + ozone * float3(0.000650, 0.001881, 0.000085);
    return m;
}

// Solve using differences of squared radii to retain precision near sea level.
float AirBoundary(float h, float y)
{
    float b = (EarthKm + h) * y;
    float c = h * (2.0 * EarthKm + h);
    if (y < HorizonCosine(h))
        return c / max(1e-6, -b + sqrt(max(0, b * b - c)));
    float top = (TopKm - h) * (2.0 * EarthKm + TopKm + h);
    return sqrt(b * b + top) - b;
}

float AirHeight(float h, float y, float t)
{
    float d = h * (2.0 * EarthKm + h) + t * (2.0 * (EarthKm + h) * y + t);
    return max(0.0, d / (sqrt(EarthKm * EarthKm + d) + EarthKm));
}

#endif
