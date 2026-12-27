#ifndef VOLUMETRIC_CLOUD_DENSITY_HLSLI
#define VOLUMETRIC_CLOUD_DENSITY_HLSLI

Texture2DArray<float4> CloudVolume : register(t0);
Texture2D<float4> CloudWeather : register(t1);
SamplerState CloudWrap : register(s0);

// Hardware filters XY. Interpolate the two periodic array slices around Z.
float4 CloudNoise(float3 uvw)
{
    float z = frac(uvw.z) * 128.0 - 0.5;
    int layer = int(floor(z));
    float4 a = CloudVolume.SampleLevel(CloudWrap, float3(uvw.xy, layer & 127), 0);
    float4 b = CloudVolume.SampleLevel(CloudWrap, float3(uvw.xy, (layer + 1) & 127), 0);
    return lerp(a, b, frac(z));
}

float CloudDensity(float3 world, float height01, float detail, out float rain)
{
    rain = 0;
    if (height01 <= 0.0 || height01 >= 1.0 || CloudShape.x <= 0.0)
        return 0;

    // Advect weather and shape together, shearing the tops downwind.
    float2 drift = Drift.xy;
    float3 p = world;
    p.xz -= drift + Drift.zw * (540.0 * height01);
    float4 weather = CloudWeather.SampleLevel(CloudWrap, p.xz / 96000.0, 0);
    rain = CloudControl.y * smoothstep(0.28, 0.76, weather.r);

    // A shallow stratus deck grows into stratocumulus and tall cumulus towers.
    float h = height01 / (0.24 + 0.76 * weather.g);
    if (h >= 1.0)
        return 0;
    float profile = smoothstep(0.015, 0.20, h) * (1.0 - smoothstep(0.33, 1.0, h));
    float threshold = 0.54 - 0.67 * (weather.r - 0.5) - 1.28 * (CloudShape.x - 0.5);
    threshold += 0.52 * (1.0 - profile);
    if (threshold >= 1.0)
        return 0;
    float body = CloudNoise(p / 12800.0).r - threshold;
    if (body <= 0.0)
        return 0;

    // Distant and shadow samples use expected erosion to preserve optical depth.
    float erosion = 0.5;
    [branch]
    if (detail > 0.0 && CloudControl.x > 0.0)
    {
        float3 q = p;
        q.xz += (weather.ba - 0.5) * (195.0 * (1.0 - h)) - 0.09 * drift;
        q.y -= Simulation.x * 2.2;
        float3 cells = CloudNoise(q / 1960.0).gba;
        if (detail > 0.6 && body < 0.30)
        {
            float3 smallCells = CloudNoise(q.zxy / 480.0).gba;
            float micro = dot(smallCells, float3(0.55, 0.30, 0.15));
            cells += (micro - 0.47) * 0.64 * smoothstep(0.6, 1.0, detail) * (1.0 - smoothstep(0.2, 0.3, body));
        }
        float fine = dot(cells, float3(0.625, 0.25, 0.125));
        float billows = lerp(fine, 1.0 - fine, smoothstep(0.06, 0.36, h));
        erosion = lerp(erosion, billows, detail);
    }
    return profile * saturate((body - 0.20 * CloudControl.x * saturate(0.5 + (erosion - 0.5) * 1.42)) * 3.65);
}

#endif
