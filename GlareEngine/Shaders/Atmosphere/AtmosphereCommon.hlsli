#ifndef ATMOSPHERE_COMMON_HLSLI
#define ATMOSPHERE_COMMON_HLSLI

// Directions point towards the emitters. Distances and extinction use kilometres.
cbuffer AtmosphereConstants : register(b2)
{
    float4 Solar;
    float4 Lunar;
    float4 KeyLight;
    float4 NightSky;
    float4 Discs;
    float EyeKm;
    float PixelAngle;
};
SamplerState AirClamp : register(s4);

static const float EarthKm = 6360.0;
static const float TopKm = 100.0;
static const float AirPi = 3.14159265;
static const float MaxAirDistance = 128.0;
static const float2 TransmissionSize = float2(256, 64);
static const float2 SkyViewSize = float2(192, 108);
static const float2 AirSize = float2(48, 48);
static const int AirSlices = 32;

float2 TexelUV(float2 uv, float2 size)
{
    return (saturate(uv) * (size - 1.0) + 0.5) / size;
}

float HorizonCosine(float h)
{
    return -sqrt(h * (2.0 * EarthKm + h)) / (EarthKm + h);
}

float3 LightTransmission(Texture2D<float4> lut, float h, float cosine)
{
    float horizon = HorizonCosine(h);
    float2 uv = sqrt(saturate(float2((cosine - horizon) / (1.0 - horizon), h / TopKm)));
    // Smooth the edge of the planet's shadow over the solar disc.
    return lut.SampleLevel(AirClamp, TexelUV(uv, TransmissionSize), 0).rgb
        * smoothstep(-0.005, 0.005, cosine - horizon);
}

// Fold azimuth around the vertical plane through both antipodal lights.
// A quadratic elevation grid concentrates samples at the horizon.
float2 AirCoordinates(float3 ray)
{
    float2 axis = Solar.xz;
    float cosPhi = dot(ray.xz, axis) * rsqrt(max(1e-12, dot(ray.xz, ray.xz) * dot(axis, axis)));
    return float2(acos(clamp(cosPhi, -1.0, 1.0)) / AirPi,
                  0.5 + 0.5 * sign(ray.y) * sqrt(abs(ray.y)));
}

float3 AirDirection(float2 uv)
{
    float y = uv.y * 2.0 - 1.0;
    y *= abs(y);
    float xz = sqrt(saturate(1.0 - y * y));
    float2 axis = Solar.xz * rsqrt(max(1e-12, dot(Solar.xz, Solar.xz)));
    float2 heading = cos(uv.x * AirPi) * axis + sin(uv.x * AirPi) * float2(-axis.y, axis.x);
    return float3(heading.x * xz, y, heading.y * xz);
}

#endif
