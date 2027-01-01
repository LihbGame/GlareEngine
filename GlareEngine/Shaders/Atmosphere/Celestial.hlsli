#ifndef GLARE_CELESTIAL_HLSLI
#define GLARE_CELESTIAL_HLSLI

// NASA SVS Deep Star Maps 2020 (galactic coordinates) and LROC colour atlas.
Texture2D<float4> MilkyWayMap : register(t23);
Texture2D<float4> MoonMap : register(t24);
SamplerState LongitudeWrap : register(s5);

// Stereographic coordinates keep stars round up to the zenith. Leave room in
// each cell for the Gaussian footprint so only one candidate needs evaluation.
float3 StarLayer(float2 p, float scale, float density, float brightness)
{
    uint2 cell = asuint(int2(floor(p)));
    uint h = cell.x * 0x9e3779b9u + cell.y * 0x85ebca6bu + 0x27d4eb2du;
    h = (h ^ (h >> 16)) * 0x7feb352du;
    h = (h ^ (h >> 15)) * 0x846ca68bu;
    h ^= h >> 16;
    float2 offset = float2(uint2(h, h >> 8) & 255u) / 255.0;
    float2 delta = frac(p) - (0.24 + 0.52 * offset);
    float weight = saturate((density * 256.0 - float(h >> 24)) * 0.125 + 0.5);
    float magnitude = float((h >> 16) & 15u) / 15.0;
    magnitude *= magnitude;
    magnitude *= magnitude;
    // Convolve the star core with the pixel footprint, preserving its energy.
    float radius = min(0.075, scale * (0.00043 + 0.00048 * magnitude));
    float width = min(0.078, length(float2(radius, scale * PixelAngle * 0.52)));
    weight *= radius * radius / (width * width);
    float profile = max(0.0, exp2(-dot(delta, delta) / (width * width)) - 0.001);
    float warmth = float((h >> 20) & 15u) / 15.0;
    float3 tint = lerp(float3(0.55, 0.74, 1.0), float3(1.0, 0.89, 0.69), warmth);
    return tint * (brightness * (0.14 + magnitude * magnitude) * profile * weight);
}

float3 NightRadiance(float3 ray, bool reflection)
{
    float s, c;
    sincos(NightSky.w, s, c);
    ray.xz = float2(c * ray.x - s * ray.z, s * ray.x + c * ray.z);

    // Orthonormal galactic frame in the rotating sky.
    float latitude = dot(ray, float3(-0.334671, 0.832447, 0.441619));
    float3 galaxy = 0.0;
    [branch]
    if (abs(latitude) < 0.38268343 && NightSky.z > 0.0)
    {
        float core = dot(ray, float3(0.903062, 0.149438, 0.402676));
        float along = dot(ray, float3(0.269212, 0.533573, -0.801764));
        // Longitude increases to the left. The atlas spans +/-22.5 degrees.
        float2 uv = 0.5 - float2(atan2(along, core) / (2.0 * AirPi), asin(latitude) * (4.0 / AirPi));
        float footprint = reflection ? 0.007 : PixelAngle;
        float mip = log2(footprint * (16384.0 / (2.0 * AirPi)));
        float3 stars = MilkyWayMap.SampleLevel(LongitudeWrap, uv, mip).rgb;
        float fade = 1.0 - smoothstep(0.24, 0.38268343, abs(latitude));
        // Keep faint dust lanes legible without saturating the galactic centre.
        float3 light = stars * float3(0.92, 1.15, 1.78);
        galaxy = (light / (1.0 + light * 3.0)) * (NightSky.z * fade);
    }

    if (!reflection && NightSky.y > 0.0)
    {
        float projection = 1.0 / (1.0 + ray.y);
        float area = (1.0 + ray.y) * (1.0 + ray.y);
        float2 p = ray.xz * projection;
        float2 q = float2(p.x + p.y, p.y - p.x) * 0.70710678;
        float3 bright = StarLayer(p * 68.0, 68.0 * projection, area * 0.21, 1.35);
        float density = 0.21 + 0.36 * exp2(-85.0 * latitude * latitude) * saturate(NightSky.z);
        float3 faint = StarLayer(q * 124.0, 102.0 * projection, area * density, 0.32);
        galaxy += NightSky.y * (bright + faint);
    }
    return galaxy * NightSky.x;
}

float3 LunarSurface(float3 ray, float footprint)
{
    // Project the visible hemisphere onto the near side of the equirectangular
    // lunar map. Keep a continuous tangent basis as the moon moves overhead.
    float3 m = Lunar.xyz;
    float3 right = float3(1.0, 0.0, 0.0) - float3(m.x, 1.0 + m.y, m.z) * (m.x / (1.0 + m.y));
    float2 xy = float2(dot(ray, right), dot(ray, cross(m, right))) / sin(Discs.y);
    float z = sqrt(saturate(1.0 - dot(xy, xy)));
    float2 uv = 0.5 + float2(atan2(xy.x, max(z, 1e-5)) / (2.0 * AirPi),
                             -asin(clamp(xy.y, -1.0, 1.0)) / AirPi);

    // Account for the shrinking projected area of texels towards the limb.
    float texels = footprint * (4096.0 / (2.0 * AirPi)) / (Discs.y * max(z, 0.18));
    float mip = max(0.0, log2(texels) - 0.4);
    float3 albedo = MoonMap.SampleLevel(AirClamp, uv, mip).rgb;
    float3 localMean = MoonMap.SampleLevel(AirClamp, uv, mip + 1.4).rgb;
    albedo = saturate(albedo + 0.50 * (albedo - localMean));
    // The source stores sRGB values. Restore linear contrast for the HDR pass.
    return pow(albedo, 2.2) * (1.30 + 0.74 * z);
}

// Incoming linear radiance for sky-facing rays. The caller clips the horizon,
// applies view transmittance and then composites the cloud layer.
float3 CelestialRadiance(float3 ray, bool reflection)
{
    float3 result = 0.0;
    [branch]
    if (!reflection && Solar.w > 0.0)
    {
        float d = length(ray - Solar.xyz);
        float disc = 1.0 - smoothstep(Discs.x - 0.00065, Discs.x + 0.00065, d);
        result += Solar.w * Discs.w * (24.0 * disc + exp2(-1800.0 * d * d));
    }

    [branch]
    if (NightSky.x > 0.0)
        result += NightRadiance(ray, reflection);

    [branch]
    if (Lunar.w > 0.0 && Discs.z > 0.0 && Discs.y > 0.0)
    {
        float d = length(ray - Lunar.xyz);
        float footprint = reflection ? 0.007 : PixelAngle;
        float edge = footprint * 0.72;
        float3 moon = float3(0.65, 0.92, 1.5) * (Discs.z * Lunar.w / 0.035);
        [branch]
        if (d < Discs.y + edge)
        {
            float coverage = 1.0 - smoothstep(Discs.y - edge, Discs.y + edge, d);
            float3 surface = LunarSurface(ray, footprint);
            result = lerp(result, moon * surface, coverage);
        }
        result += moon * (0.08 * exp2(-590.0 * d * d) + 0.016 * exp2(-61.0 * d * d));
    }
    return result;
}

#endif
