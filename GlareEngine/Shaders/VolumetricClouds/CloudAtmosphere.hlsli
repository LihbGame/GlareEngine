#ifndef CLOUD_ATMOSPHERE_HLSLI
#define CLOUD_ATMOSPHERE_HLSLI

#include "../Atmosphere/AtmosphereCommon.hlsli"
#include "../Atmosphere/Celestial.hlsli"

static const float ShadowExtent = 16000.0;
Texture2D<float4> AirTransmission : register(t20);
Texture2D<float4> SkyView : register(t21);
Texture2D<float4> AirVolume : register(t22);

float3 KeyTransmission(float h, float y)
{
    float3 tint = lerp(1.0, float3(0.30, 0.63, 1.25), NightSky.x);
    return LightTransmission(AirTransmission, h, y) * tint;
}

float3 SunTint(float4 light)
{
    return KeyTransmission(0.0, light.y) * 1.25;
}

float3 SampleSkyView(float3 ray)
{
    float2 uv = AirCoordinates(ray);
    uv.y = max(0.0, uv.y * 2.0 - 1.0);
    return SkyView.SampleLevel(AirClamp, TexelUV(uv, SkyViewSize), 0).rgb;
}

float3 AerialPerspective(float3 ray, float pathKm, out float3 transmission)
{
    float2 uv = TexelUV(AirCoordinates(ray), AirSize);
    float depth = sqrt(saturate(pathKm / MaxAirDistance)) * (AirSlices - 1);
    float slice = min(floor(depth), AirSlices - 2);
    float2 lower = float2(uv.x, (uv.y + slice) / AirSlices);
    float2 upper = lower + float2(0, 1.0 / AirSlices);
    float4 air = lerp(AirVolume.SampleLevel(AirClamp, lower, 0),
                      AirVolume.SampleLevel(AirClamp, upper, 0), depth - slice);
    transmission = air.a;
    return air.rgb;
}

float3 SkyRadiance(float3 ray, bool reflection)
{
    float3 sky = SampleSkyView(ray);
    if (ray.y > 0.0)
        sky += CelestialRadiance(ray, reflection) * LightTransmission(AirTransmission, EyeKm, ray.y);
    return sky;
}

float3 OpenWater(float4 light)
{
    return float3(0.012, 0.095, 0.145) * (0.015 + 0.20 * Solar.w + 0.78 * light.w);
}

float3 OceanBackground(float3 ray, float4 light, float eyeMeters)
{
    float blend = smoothstep(40.0, 900.0, eyeMeters) * smoothstep(0.01, 0.065, -ray.y);
    if (blend <= 0.0)
        return SampleSkyView(ray);

    float3 transmission;
    float3 air = AerialPerspective(ray, EyeKm / -ray.y, transmission);
    return lerp(SampleSkyView(ray), air + OpenWater(light) * transmission, blend);
}

#endif
