#ifndef ATMOSPHERE_SCATTERING_HLSLI
#define ATMOSPHERE_SCATTERING_HLSLI
#include "Medium.hlsli"
Texture2D<float4> Transmittance : register(t0);
Texture2D<float4> MultipleScattering : register(t1);
RWTexture2D<float4> Result : register(u0);

float2 PhaseFunctions(float mu)
{
    const float g = 0.8;
    float rayleigh = (3.0 / (16.0 * AirPi)) * (1.0 + mu * mu);
    float d = max(0.001, 1.0 + g * g - 2.0 * g * mu);
    return rayleigh * float2(1.0, (2.0 * (1.0 - g * g) / (2.0 + g * g)) * rsqrt(d) / d);
}

float3 InScattering(Medium m, float h, float y, float2 phase)
{
    float2 uv = float2(y * 0.5 + 0.5, sqrt(h / TopKm));
    float3 diffuse = MultipleScattering.SampleLevel(AirClamp, TexelUV(uv, 32.0), 0).rgb;
    return LightTransmission(Transmittance, h, y) * (m.Rayleigh * phase.x + m.Mie * phase.y)
        + diffuse * (m.Rayleigh + m.Mie);
}

void IntegrateSegment(float3 ray, float start, float end, inout float3 radiance, inout float3 viewT)
{
    float t = (start + end) * 0.5;
    float h = AirHeight(EyeKm, ray.y, t);
    Medium m = SampleMedium(h);
    float mu = dot(ray, Solar.xyz);
    float sunY = ((EarthKm + EyeKm) * Solar.y + t * mu) / (EarthKm + h);
    float3 source = 0.0;
    if (Solar.w > 0.0)
        source += InScattering(m, h, sunY, PhaseFunctions(mu)) * Solar.w;
    if (Lunar.w > 0.0)
        source += InScattering(m, h, -sunY, PhaseFunctions(-mu)) * Lunar.w * float3(0.30, 0.63, 1.25);
    float3 segment = exp(-m.Extinction * (end - start));
    // Match the engine's relative HDR light units. Add a faint diffuse night sky.
    float3 emission = 10.5 * source / m.Extinction + NightSky.x * float3(0.0015, 0.005, 0.016);
    radiance += viewT * (1.0 - segment) * emission;
    viewT *= segment;
}

#endif
