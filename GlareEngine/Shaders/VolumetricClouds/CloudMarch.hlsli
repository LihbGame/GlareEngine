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
float2 CloudInterval(float altitude, float rayY, float2 layer, float limit = TraceLimit)
{
    float2 outer = SphereInterval(altitude, rayY, layer.x + layer.y);
    float2 inner = SphereInterval(altitude, rayY, layer.x);
    float start = max(0.0, outer.x);
    float end = min(limit, outer.y);
    if (altitude < layer.x)
        start = inner.y;
    else if (inner.x >= 0.0)
        end = min(end, inner.x);
    return float2(start, end);
}

// Each pair stores base and depth in metres. Keep a clear gap when users
// raise the lower deck beyond the usual altitude of the middle clouds.
float2 UpperLayer(bool high)
{
    float midBase = max(5200.0, CloudShape.z + CloudShape.w + 650.0);
    return high ? float2(max(9200.0, midBase + 3000.0), 340.0) : float2(midBase, 520.0);
}

float CloudHeight(float3 p, float2 layer)
{
    float2 delta = p.xz - Eye.xz;
    float altitude = p.y + dot(delta, delta) * (0.5 / PlanetRadius);
    return (altitude - layer.x) / layer.y;
}

float2 CloudExtinction(float3 p, float h, float3 detail, out float rain)
{
    float2 density = CloudDensity(p, h, detail, rain);
    return density * (0.010 * CloudShape.y) * (1.0 + rain * 0.85);
}

// Concentrate light samples near the scattering event. Widen the cone as
// the segments grow to approximate the penumbra from surrounding condensate.
float2 SunOpticalDepth(float3 p, float h, bool coarse, float relief, float phase)
{
    const float3 cone[6] = {
        float3(0.38, -0.12, 0.81), float3(-0.67, 0.34, -0.48),
        float3(0.05, 0.86, -0.41), float3(0.92, 0.14, 0.22),
        float3(-0.72, -0.43, 0.54), float3(0.35, -0.88, -0.09)
    };
    int count = coarse ? 4 : 6;
    float span = min(5400.0, (1.0 - h) * CloudShape.w / max(0.05, Sun.y));
    // Keep scattering depth separate from the additional absorption by rain.
    float2 depth = 0.0;
    float last = 0.0;
    [loop]
    for (int i = 0; i < count; ++i)
    {
        float f = (i + 1.0) / count;
        float next = span * f * f * f;
        // A far stratum can span kilometres. Vary its sample along the
        // light ray so neighbouring strata do not stamp hard shadow bands.
        float width = next - last;
        float unresolved = smoothstep(140.0, 1050.0, width);
        float xi = frac(phase + 0.75487767 * i);
        float t = last + width * lerp(0.5, xi, coarse ? 0.0 : 0.90 * unresolved);
        float3 samplePos = p + t * (Sun.xyz + cone[i] * 0.055);
        float rain;
        float sampleH = CloudHeight(samplePos, CloudShape.zw);
        if (sampleH >= 1.0)
            break;
        // Resolve medium-scale relief locally, without projecting wisps
        // through the cloud or casting sub-step shadows in the distance.
        float local = i == 0 ? relief : 0.0;
        if (CloudNoiseProfile == CauliflowerProfile && CloudAmounts.x > 0.0 && i == 1)
            local = relief * (1.0 - smoothstep(90.0, 230.0, t));
        float density = CloudDensity(samplePos, sampleH, float3(local, 0.0, 0.0), rain).x;
        // The entire stratum is unlikely to have the point density.
        // Bound its influence smoothly while keeping local extinction intact.
        float d = density * (0.010 * CloudShape.y) * width;
        float excess = max(0.0, d - 1.25);
        d = min(d, 1.25) + excess / (1.0 + 0.48 * excess);
        depth += d * float2(1.0, 1.0 + rain * 0.85);
        if (depth.y > 14.0)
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

// At grazing sun angles, long paths leave a warm direct beam and cooler
// diffuse light. Tint them separately to retain shadow detail inside the cloud.
float SunsetAmount()
{
    float strength = CloudLook.y * (1.0 - smoothstep(0.04, 0.39, Sun.y)) * saturate(Sun.w * 2.0);
    return strength / (0.65 + 0.675 * strength);
}

float3 CloudAmbientScale()
{
    float daylight = smoothstep(-0.13, 0.12, Solar.y) * Solar.w;
    float3 dusk = lerp(float3(1.0, 0.58, 0.49), 1.0, smoothstep(-0.06, 0.15, Solar.y));
    return dusk * daylight + float3(0.44, 0.61, 1.0) * (0.009 * NightSky.x + Lunar.w * 0.56);
}

float3 CloudSource(float3 ambient, float3 direct, float h, float tau, float mu)
{
    float sunset = SunsetAmount();
    float lit = exp(-0.72 * tau);
    float3 ember = lerp(float3(1.42, 0.30, 0.35), float3(1.27, 0.76, 0.40),
                        saturate(0.70 * lit + 0.48 * h));
    float3 violet = lerp(float3(0.87, 0.48, 1.03), float3(1.30, 0.64, 0.89), lit);
    // Restrict the magenta ramp to the more saturated lighting presets.
    float vivid = smoothstep(0.25, 1.3, CloudLook.y);
    violet = lerp(float3(1.0, 0.99, 0.98), violet, vivid);
    ember = lerp(float3(1.08, 0.98, 0.89), ember, vivid);
    ambient *= lerp(1.0, violet, sunset);
    direct *= lerp(1.0, ember, sunset);
    // Forward scattering from exposed, optically thin cloud rims.
    float rim = CloudLook.w * smoothstep(0.67, 0.995, mu) * lit * (1.0 - 0.55 * lit);
    // A rose transition between amber rims and violet shadows. Keep the
    // strongest chroma on partially illuminated folds, away from the disk.
    float twilight = sunset * (4.0 * lit * (1.0 - lit));
    direct *= lerp(1.0, float3(1.15, 0.68, 0.94), twilight * vivid);
    float3 rimTint = lerp(1.0, float3(1.10, 0.76, 0.54), sunset);
    return ambient + direct * (1.0 + rimTint * rim * 0.85);
}

// Approximate diffraction bands with three representative wavelengths.
// Evaluate once per ray, before aerial perspective, so the effect follows
// thin cloud margins in both the camera and the reflected sky.
float3 Iridescence(float3 radiance, float transmission, float mu, float3 p)
{
    float thin = smoothstep(0.015, 0.42, transmission) * (1.0 - smoothstep(0.84, 1.0, transmission));
    float amount = thin * smoothstep(0.80, 0.985, mu) * CloudLook.z * saturate(Sun.w * 2.0);
    if (amount <= 0.001)
        return radiance;
    float2 droplets = CloudNoise(p / 14800.0).rg;
    float angle = sqrt(max(0.0, 2.0 - 2.0 * mu));
    float phase = angle * (19.0 + 6.0 * droplets.r) + 1.8 * (1.0 - transmission)
                + 3.5 * (droplets.g - 0.5);
    float3 bands = 0.5 + 0.5 * cos(phase * float3(0.82, 1.0, 1.21) + float3(0.0, 0.85, 1.7));
    // Normalize luminance so colour bands do not turn into dark rings.
    float3 tint = 0.24 + 1.10 * bands;
    tint /= max(0.35, dot(tint, float3(0.30, 0.59, 0.11)));
    float brightness = dot(radiance, float3(0.30, 0.59, 0.11));
    float3 pearly = lerp(radiance, brightness.xxx, 0.66) * tint;
    return lerp(radiance, pearly, saturate(amount * 0.56));
}

float3 CloudLighting(float skyAccess, float h, float rain, float2 lightDepth, float mu, float3 phases, float upperSun)
{
    // Successive scattering orders lose directionality and see a lower
    // effective optical depth. Keep the extinction of the view ray unchanged.
    float tau = lightDepth.y;
    float3 orders = exp(-tau * float3(1.0, 0.36, 0.13));
    // Beer-Powder applies to the first scattering order on the sunlit face.
    // Looking into the sun, retain the HG forward lobe and bright rims.
    float powder = 2.0 * (1.0 - exp(-2.0 * lightDepth.x));
    float backlit = smoothstep(-0.32, 0.74, mu);
    orders.x *= lerp(1.0, powder, CloudLook.x * (1.0 - backlit));
    float direct = dot(orders, phases);
    // Diffuse light reaches even a shaded base. Mix the cooler skylight
    // with light scattered through the cloud at the current sun elevation.
    float3 ambient = lerp(float3(0.135, 0.166, 0.211), float3(0.36, 0.425, 0.51), skyAccess);
    ambient *= 0.78 + 0.22 * smoothstep(0.02, 0.5, h);
    float altitudeKm = (CloudShape.z + h * CloudShape.w) * 0.001;
    float3 sunT = KeyTransmission(altitudeKm, Sun.y);
    float bounce = 0.115 * exp(-0.07 * tau) * (1.0 - exp(-0.7 * tau));
    ambient += sunT * (Sun.w * upperSun * bounce);
    // Soften the narrow forward peak without clipping the solar disc.
    direct /= 1.0 + 0.18 * direct;
    float3 sunlight = sunT * Sun.w * (0.54 + 0.06 * Sun.y);
    return CloudSource(ambient * CloudAmbientScale(), sunlight * direct * upperSun,
                       h, tau, mu) * (1.0 - 0.39 * rain);
}

float DistanceFade(float t)
{
    return 1.0 - smoothstep(55000.0, TraceLimit, t);
}

float UpperExtinction(float2 xz, float h, bool high)
{
    if (high)
        return Cirrus(xz, h) * (0.00091 * CloudAmounts.w * CloudShape.y);
    return Altocumulus(xz, h) * (0.0036 * CloudAmounts.z * CloudShape.y);
}

// Project every scattering point onto the weather field above it. A single
// coverage lookup per deck approximates average shadowing without resolving
// individual tufts or coupling distant clouds to the first sample on the ray.
float DeckSunlight(float3 p, bool high)
{
    if ((high ? CloudAmounts.w : CloudAmounts.z) <= 0.0 || Sun.y <= 0.0)
        return 1.0;
    float2 layer = UpperLayer(high);
    float t = (layer.x + 0.5 * layer.y - p.y) / Sun.y;
    if (t >= TraceLimit)
        return 1.0;
    float2 xz = p.xz + Sun.xz * t;
    float column;
    if (high)
        column = 0.085 * CloudAmounts.w * HighField(HighWeather(CirrusFlow(xz, 0.5)).r);
    else
    {
        float field = MidField(MidWeather(xz - MidSpeed * Drift.xy).r);
        column = 0.32 * CloudAmounts.z * field * field;
    }
    float depth = column * CloudShape.y / Sun.y;
    return 0.35 + 0.65 * exp(-depth * DistanceFade(t));
}

// Thin upper layers use a short march and a local slab approximation for
// sunlight. All layers share the view's step budget and visibility moments.
void TraceUpper(float3 ray, float2 interval, bool high, int steps, float jitter,
                float3 phases, inout float4 cloud, inout float2 moments)
{
    float2 layer = UpperLayer(high);
    float dt = (interval.y - interval.x) / steps;
    float3 sunT = KeyTransmission(layer.x * 0.001, Sun.y);
    float3 sunlight = sunT * Sun.w * (0.56 + 0.36 * Sun.y);
    float3 skylight = float3(0.32, 0.415, 0.56) * CloudAmbientScale();
    [loop]
    for (int i = 0; i < steps; ++i)
    {
        float t = interval.x + (i + jitter) * dt;
        float3 p = Eye.xyz + ray * t;
        float h = saturate(CloudHeight(p, layer));
        float sigma = UpperExtinction(p.xz, h, high);
        if (sigma <= 0.0)
            continue;

        float upperSun = high ? 1.0 : DeckSunlight(p, true);
        float tau = sigma * (1.0 - h) * layer.y / max(0.18, Sun.y);
        float direct = dot(exp(-tau * float3(1.0, 0.36, 0.13)), phases);
        float opacity = 1.0 - exp(-sigma * dt * DistanceFade(t));
        float weight = cloud.a * opacity;
        cloud.rgb += weight * CloudSource(skylight, sunlight * (direct * 0.69 * upperSun), h, tau, dot(ray, Sun.xyz));
        moments += weight * float2(t, high ? HighSpeed : MidSpeed);
        cloud.a *= 1.0 - opacity;
        if (cloud.a < 0.004)
            break;
    }
}

void TraceLow(float3 ray, float2 interval, float budget, float2 jitter, bool reflection,
              float mu, float3 phases, inout float4 cloud, inout float2 moments)
{
    float span = interval.y - interval.x;
    // Short rays ending on nearby geometry need fewer steps when flying in cloud.
    const float fullBudgetSpan = 13000.0;
    float count = budget * lerp(reflection ? 0.57 : 0.72, 1.0, saturate(span / fullBudgetSpan));
    int steps = max(4, int(count * saturate(span / 1200.0)));
    // Near the horizon the shell exit can move tens of kilometres between
    // adjacent rays. Put that extra distance into the far steps so the
    // cloud around the camera keeps a consistent sampling density.
    float nearEntry = reflection ? 0.0 : 1.0 - smoothstep(0.0, 5000.0, interval.x);
    float tail = max(0.0, span - fullBudgetSpan) * nearEntry;
    // Shift steps toward the camera without moving the shell exit or increasing the budget.
    float firstSlope = lerp(0.38, 0.22, nearEntry);

    // Share all lighting work between two opacity estimates. Only once
    // the ray is complete do we know if a thin sample was backed by cloud.
    float4 fringeCloud = cloud;
    float2 fringeMoments = moments;
    float start = interval.x;
    [loop]
    for (int i = 0; i < steps; ++i)
    {
        float f = (i + 1.0) / steps;
        float ramp = lerp(f, f * f, nearEntry);
        float end = interval.x + (span - tail) * f * lerp(firstSlope, 1.0, ramp) + tail * f * f * f;
        float dt = end - start;
        float t = start + jitter.x * dt;
        start = end;
        float3 p = Eye.xyz + t * ray;
        float h = saturate(CloudHeight(p, CloudShape.zw));
        float rain;
        float3 detail = 0.0;
        if (!reflection)
        {
            // Fade each band by both camera distance and the length of the current stratum.
            detail.x = (1.0 - smoothstep(9000.0, 24000.0, t)) * (1.0 - smoothstep(80.0, 300.0, dt));
            detail.y = (1.0 - smoothstep(3500.0, 10000.0, t)) * (1.0 - smoothstep(30.0, 115.0, dt))
                     * smoothstep(0.04, 0.16, cloud.a);
            detail.z = (1.0 - smoothstep(2500.0, 6500.0, t)) * (1.0 - smoothstep(24.0, 80.0, dt));
        }
        float2 extinction = CloudExtinction(p, h, detail, rain);
        float2 opticalDepth = extinction * dt * DistanceFade(t);
        if (max(opticalDepth.x, opticalDepth.y) < 0.0001)
            continue;
        float upperSun = DeckSunlight(p, false) * DeckSunlight(p, true);
        float relief = detail.x * smoothstep(0.25, 0.80, cloud.a);
        float2 lightDepth = SunOpticalDepth(p, h, reflection, relief, jitter.y + i * 0.61803399);
        float2 transmittance = exp(-opticalDepth);
        float2 weight = float2(cloud.a, fringeCloud.a) * (1.0 - transmittance);
        // Shorten the sky probe in dense cloud to resolve the illuminated skin.
        float skyAccess = smoothstep(0.0, 0.7, h);
        if (!reflection && cloud.a > 0.15)
        {
            float rise = min(105.0, CloudShape.w * 0.07) * rsqrt(max(1.0, CloudShape.y));
            float3 offset = float3(0, rise, 0);
            if (CloudNoiseProfile == CauliflowerProfile && CloudAmounts.x > 0.0 && Sun.y > 0.0)
            {
                // The vertical probe stays buried under a deep cluster.
                // Sample the sunward sky through gaps between lower lobes.
                float tilt = 0.82 * saturate(Sun.w) * (1.0 - smoothstep(0.08, 0.32, h));
                offset = rise * normalize(lerp(float3(0, 1, 0), Sun.xyz, tilt));
            }
            float overheadRain;
            float overhead = CloudExtinction(p + offset, h + offset.y / CloudShape.w,
                                             float3(0.6 * detail.x, 0.0, 0.0), overheadRain).x;
            // Include the near segment so a single gap overhead cannot light
            // an entire dense face. Softer attenuation models diffuse fill.
            float column = rise * lerp(extinction.x, overhead, 0.82);
            float visibility = rcp(1.0 + 2.5 * column);
            skyAccess = lerp(skyAccess, visibility, 0.76 * smoothstep(0.15, 0.50, cloud.a));
        }
        float3 source = CloudLighting(skyAccess, h, rain, lightDepth, mu, phases, upperSun);
        cloud.rgb += weight.x * source;
        fringeCloud.rgb += weight.y * source;
        moments += weight.x * float2(t, 1.0);
        fringeMoments += weight.y * float2(t, 1.0);
        cloud.a *= transmittance.x;
        fringeCloud.a *= transmittance.y;
        if (cloud.a < 0.004)
            break;
    }

    float edge = smoothstep(0.06, 0.52, cloud.a);
    cloud = lerp(cloud, fringeCloud, edge);
    moments = lerp(moments, fringeMoments, edge);
}

// RGB is premultiplied radiance, A is remaining transmittance. The two
// visibility-weighted moments are distance and relative advection speed.
float4 TraceCloud(float3 ray, float2 jitter, bool reflection, out float2 moments, float maxDistance = TraceLimit)
{
    moments = 0.0;
    float4 cloud = float4(0, 0, 0, 1);
    if (CloudShape.x <= 0.0 || CloudShape.y <= 0.0 || !any(CloudAmounts > 0.0))
        return cloud;

    float mu = clamp(dot(ray, Sun.xyz), -1.0, 1.0);
    float3 phases = float3(0.53 * PhaseHG(mu, 0.55) + 0.47 * PhaseHG(mu, -0.25),
                           0.47 * PhaseHG(mu, 0.24), 0.23 * PhaseHG(mu, 0.09));
    float2 low = CloudInterval(Eye.y, ray.y, CloudShape.zw, maxDistance);
    float2 mid = CloudInterval(Eye.y, ray.y, UpperLayer(false), maxDistance);
    float2 top = CloudInterval(Eye.y, ray.y, UpperLayer(true), maxDistance);
    int budget = reflection ? 44 : int(CloudControl.z);
    int midSteps = CloudAmounts.z > 0.0 && mid.y > mid.x ? max(6, budget / 10) : 0;
    int highSteps = CloudAmounts.w > 0.0 && top.y > top.x ? max(3, budget / 32) : 0;
    int lowSteps = any(CloudAmounts.xy > 0.0) && low.y > low.x ? budget - midSteps - highSteps : 0;

    // The clear gaps exceed the horizon curvature within TraceLimit. A ray
    // crossing multiple shells therefore visits them in radial order.
    float2 fallback = 0.0;
    [loop]
    for (int i = 0; i < 3; ++i)
    {
        int index = ray.y < 0.0 ? 2 - i : i;
        bool high = index == 2;
        int steps = index == 0 ? lowSteps : (high ? highSteps : midSteps);
        if (steps == 0)
            continue;
        float2 interval = index == 0 ? low : (high ? top : mid);
        if (fallback.x == 0.0)
        {
            fallback.x = lerp(interval.x, interval.y, index == 0 ? 0.18 : 0.5);
            fallback.y = index == 0 ? 1.0 : (high ? HighSpeed : MidSpeed);
        }
        if (index == 0)
            TraceLow(ray, interval, steps, jitter, reflection, mu, phases, cloud, moments);
        else
            TraceUpper(ray, interval, high, steps, jitter.x, phases, cloud, moments);
        if (cloud.a < 0.004)
            break;
    }
    float opacity = 1.0 - cloud.a;
    moments /= max(1e-5, opacity);
    float distance = moments.x;
    if (distance > 0.0)
    {
        float3 anchor = Eye.xyz + ray * distance;
        anchor.xz -= Drift.xy * moments.y;
        cloud.rgb = Iridescence(cloud.rgb, cloud.a, mu, anchor);
        float3 transmission;
        float pathKm = distance * 0.001 * Simulation.w * (1.0 + 0.55 * smoothstep(6000.0, 32000.0, distance));
        float3 air = AerialPerspective(ray, pathKm, transmission);
        cloud.rgb = cloud.rgb * transmission + air * (1.0 - cloud.a);
    }
    else
    {
        // A jittered ray may miss a thin wisp. Use the nearest active layer
        // as a reprojection anchor without introducing atmospheric radiance.
        moments = fallback;
    }
    return cloud;
}

#endif
