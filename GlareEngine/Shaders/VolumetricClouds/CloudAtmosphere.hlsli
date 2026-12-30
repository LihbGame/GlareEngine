#ifndef CLOUD_ATMOSPHERE_HLSLI
#define CLOUD_ATMOSPHERE_HLSLI

static const float ShadowExtent = 16000.0;

// Kilometres and inverse kilometres, with Earth-like density profiles.
static const float3 RayleighBeta = float3(0.005802, 0.013558, 0.033100);
// Clear-weather aerosol concentration relative to a hazier reference atmosphere.
static const float AerosolScale = 0.42;
static const float MieBeta = 0.003996 * AerosolScale;
static const float MieExtinction = MieBeta + 0.000444 * AerosolScale;
static const float2 ScaleHeight = float2(8.0, 1.2);
static const float EarthKm = 6360.0;

// Approximate the optical column to the sun. The curvature term gives a
// finite grazing column instead of the plane-parallel 1 / cos(theta) pole.
float3 SunTransmittance(float2 density, float sunY)
{
    float2 column = density * ScaleHeight * rsqrt(sunY * sunY + 0.63662 * ScaleHeight / EarthKm);
    return exp(-RayleighBeta * column.x - MieExtinction * column.y);
}

float3 SunTint(float4 Sun)
{
    return SunTransmittance(1.0, max(0.0, Sun.y)) * 1.25;
}

// Integrate single scattering along a curved atmosphere segment. Mie uses
// the Cornette-Shanks phase approximation, distinct from the cloud droplet HG.
float3 IntegrateAir(float rayY, float mu, float eyeKm, float pathKm, float4 Sun,
                    int steps, out float3 transmittance)
{
    float y = max(rayY, 0.0);
    float b = (EarthKm + eyeKm) * y;
    float c = max(0.0, (60.0 - eyeKm) * (2.0 * EarthKm + 60.0 + eyeKm));
    float span = min(pathKm, c / max(0.001, sqrt(b * b + c) + b));
    const float g = 0.78;
    float d = max(0.001, 1.0 + g * g - 2.0 * g * mu);
    float phaseR = 0.0596831 * (1.0 + mu * mu);
    float phaseM = phaseR * (2.0 * (1.0 - g * g) / (2.0 + g * g)) * rsqrt(d) / d;
    float3 radiance = 0.0;
    transmittance = 1.0;
    float last = 0.0;
    [loop]
    for (int i = 0; i < steps; ++i)
    {
        float u = (i + 1.0) / steps;
        float end = span * u * u;
        float t = (last + end) * 0.5;
        float h = max(0.0, eyeKm + t * (rayY + t * (1.0 - y * y) / (2.0 * EarthKm)));
        float2 density = exp(-h / ScaleHeight);
        float3 rayleigh = RayleighBeta * density.x;
        float3 extinction = rayleigh + MieExtinction * density.y;
        float localSunY = max(0.0, Sun.y + t * (mu - y * Sun.y) / EarthKm);
        float3 sunLight = SunTransmittance(density, localSunY);
        float3 scatter = rayleigh * phaseR + MieBeta * density.y * phaseM;
        float3 segment = exp(-extinction * (end - last));
        // A small diffuse sky term approximates higher orders in clear air.
        float3 source = sunLight * scatter / max(extinction, 1e-8) * Sun.w;
        source += float3(0.004, 0.010, 0.027) * (0.28 + 0.72 * Sun.w);
        radiance += transmittance * (1.0 - segment) * source;
        transmittance *= segment;
        last = end;
    }
    return radiance * 10.5;
}

float3 HorizonRadiance(float sunCos, float4 Sun)
{
    float3 transmittance;
    return IntegrateAir(0.0, sunCos, 0.0, 1000.0, Sun, 16, transmittance);
}

// Omit the disc when the material BRDF integrates the sun separately.
float3 SkyRadiance(float3 ray, bool reflection, float4 Sun, float eyeMeters)
{
    float mu = clamp(dot(ray, Sun.xyz), -1.0, 1.0);
    float3 transmittance;
    float3 sky = IntegrateAir(saturate(ray.y), mu, max(0.0, eyeMeters * 0.001), 1000.0,
                              Sun, reflection ? 10 : 16, transmittance);
    if (!reflection && ray.y > 0.0)
    {
        float disc = smoothstep(0.999983, 0.999994, mu);
        sky += transmittance * Sun.w * (disc * 24.0 + exp2(3600.0 * (mu - 1.0)));
    }
    return sky;
}

// At flight altitude distant waves are unresolved. Continue their mean
// radiance beyond the finite ocean mesh instead of showing sky below it.
float3 OpenWater(float4 sun)
{
    return float3(0.012, 0.095, 0.145) * (0.22 + 0.78 * sun.w);
}

float3 OceanBackground(float3 ray, float4 sun, float eyeMeters)
{
    float blend = smoothstep(40.0, 900.0, eyeMeters) * smoothstep(0.01, 0.065, -ray.y);
    if (blend <= 0.0)
        return SkyRadiance(ray, false, sun, eyeMeters);

    float3 transmission;
    float eyeKm = eyeMeters * 0.001;
    float3 air = IntegrateAir(ray.y, dot(ray, sun.xyz), eyeKm, eyeKm / -ray.y, sun, 8, transmission);
    float3 water = air + OpenWater(sun) * transmission;
    if (blend >= 1.0)
        return water;
    return lerp(SkyRadiance(ray, false, sun, eyeMeters), water, blend);
}

#endif
