#include "OceanAtmosphere.hlsli"
#include "OceanFoam.hlsli"

Texture2D<float4> Displacement[3] : register(t0);
Texture2D<float4> Swell : register(t3);
Texture2D<float4> Chop : register(t4);
Texture2D<float4> Ripples : register(t5);
Texture2D<float2> FoamTrail : register(t6);
Texture2D<float4> CloudReflection : register(t7);
Texture2D<float> CloudShadow : register(t8);
SamplerState CloudClamp : register(s1);
SamplerState OceanSampler : register(s0);

// Unpolarized dielectric Fresnel at an air/water interface.
float WaterFresnel(float cosine)
{
    const float eta = 1.333;
    float c = saturate(cosine);
    float t = sqrt(1.0 - (1.0 - c * c) / (eta * eta));
    float s = (c - eta * t) / (c + eta * t);
    float p = (eta * c - t) / (eta * c + t);
    return 0.5 * (s * s + p * p);
}

float SunGlitter(float3 n, float3 v, float alpha)
{
    float3 h = v + Sun.xyz;
    h *= rsqrt(max(dot(h, h), 1e-7));
    float nv = max(dot(n, v), 0.001);
    float nl = saturate(dot(n, Sun.xyz));
    float nh = saturate(dot(n, h));
    float a2 = alpha * alpha;
    // Avoid cancellation near the center of narrow highlights.
    float3 nhCross = cross(n, h);
    float d = dot(nhCross, nhCross) + nh * nh * a2;
    float distribution = a2 / max(3.141593 * d * d, 1e-8);
    float masking = nl * sqrt(nv * nv * (1.0 - a2) + a2);
    float shadowing = nv * sqrt(nl * nl * (1.0 - a2) + a2);
    float visibility = 0.5 / max(masking + shadowing, 1e-5);
    return distribution * visibility * WaterFresnel(dot(v, h)) * nl;
}

// Trace the sunward wave profile in material coordinates, including horizontal chop.
// The sampled horizon occludes direct light, while the lee face can transmit it.
float WaveVisibility(float2 p, float3 world, float distanceToEye)
{
    [branch]
    if (Sun.y > 0.83 || distanceToEye > 550.0)
        return 1.0;
    float2 heading = normalize(Sun.xz);
    float tangent = Sun.y / length(Sun.xz);
    float horizon = -1.0;
    [unroll]
    for (uint i = 0; i < 7; ++i)
    {
        float stepLength = 0.7 * exp2(1.12 * i);
        float2 q = p + heading * stepLength;
        float3 d = Displacement[0].SampleLevel(OceanSampler, OceanUV(q, 0), 0).xyz;
        float3 chop = Displacement[1].SampleLevel(OceanSampler, OceanUV(q, 1), 0).xyz;
        float2 delta = q - world.xz + d.xz + ToWorldXZ(chop.xz, 1);
        float height = d.y + chop.y - world.y - 0.055;
        horizon = max(horizon, height / max(0.18, dot(delta, heading)));
    }
    float blocked = smoothstep(tangent - 0.058, tangent + 0.048, horizon);
    return 1.0 - blocked * (1.0 - smoothstep(170.0, 550.0, distanceToEye))
                         * (1.0 - smoothstep(0.65, 0.83, Sun.y));
}

float3 WaterColumn(float2 p, float3 v, float3 n, float crest, float sunVisibility,
                   float3 sunlight, float footprint)
{
    float3 ray = refract(-v, n, 1.0 / 1.333);
    float3 sunRay = refract(-Sun.xyz, float3(0, 1, 0), 1.0 / 1.333);
    float3 extinction = float3(0.47, 0.119, 0.062) * Eye.w;
    float3 scatter = float3(0.0018, 0.0089, 0.0102);
    float cosine = dot(ray, sunRay);
    float forward = pow(saturate(dot(ray.xz, Sun.xz) * 1.5), 3.0);

    // Integrate direct in-scattering over a homogeneous deep column. Both legs
    // of the optical path attenuate the light before it reaches the observer.
    float viewDepth = max(0.18, -ray.y);
    float3 loss = extinction * (1.0 + viewDepth / max(0.25, -sunRay.y));
    float3 column = scatter * (1.0 - exp(-loss * 40.0)) / loss;
    float3 water = column * (float3(0.24, 0.40, 0.59) +
        sunlight * (0.19 + 0.62 * sunVisibility) * (0.42 + Sun.y + 0.18 * cosine * cosine));

    // Refract the view into a shallow layer of entrained bubbles below breaking waves.
    float2 q = p + ray.xz * (0.48 / viewDepth);
    float submerged = Chop.SampleLevel(OceanSampler, OceanUV(q, 1), 1.0).z;
    float bubbles = saturate(Optics.x * submerged) * (1.0 - smoothstep(0.08, 0.52, footprint));
    water += float3(0.018, 0.18, 0.19) * bubbles * exp(-extinction * (1.4 / viewDepth));

    // The narrow rim of a steep crest has a much shorter path to sunlight.
    float thickness = lerp(15.0, 0.72, crest) / max(0.35, viewDepth);
    float3 through = exp(-extinction * thickness);
    float lee = saturate(0.52 - 1.8 * dot(n, Sun.xyz));
    float transmission = crest * (0.20 + 0.80 * forward) * (0.38 + lee);
    water += sunlight * float3(0.045, 0.54, 0.72) * through * transmission * Waves.w;
    return water;
}

float4 main(OceanVertex input) : SV_Target
{
    float2 p = input.baseXZ;
    float3 viewDelta = Eye.xyz - input.world;
    float distanceToEye = max(length(viewDelta), 1e-4);
    float3 v = viewDelta / distanceToEye;
    float2 dx = ddx_fine(p);
    float2 dy = ddy_fine(p);
    float footprint = max(length(dx), length(dy));

    // Anisotropic filtering preserves detail across a grazing pixel's short axis.
    // Limit the extension along its long axis because the surface has only four mips.
    float area = abs(dx.x * dy.y - dx.y * dy.x);
    float filteredWidth = max(sqrt(area), 0.67 * footprint);
    float3 resolved = 1.0 - smoothstep(6.0, 19.0, filteredWidth * OceanResolution / Lengths.xyz);
    float4 swell = Swell.Sample(OceanSampler, OceanUV(p, 0)) * resolved.x;
    float4 chop = Chop.Sample(OceanSampler, OceanUV(p, 1)) * resolved.y;
    float4 ripple = Ripples.Sample(OceanSampler, OceanUV(p, 2)) * resolved.z;
    float2 macroSlope = ToWorldXZ(swell.xy, 0) + ToWorldXZ(chop.xy, 1);
    float2 slope = macroSlope + ToWorldXZ(ripple.xy, 2);

    float2 capillaryUV = OceanUV(p * 3.73 - Wind.xy * (Simulation.x * 1.14), 1) * (Lengths.y / Lengths.z);
    float2 capillary = Ripples.Sample(OceanSampler, capillaryUV).xy;
    slope += 0.34 * Optics.y * ToWorldXZ(capillary, 1) * (1.0 - smoothstep(0.016, 0.068, footprint));

    float compression = swell.w + chop.w + ripple.w;
    float breakers = smoothstep(0.10, 0.37, swell.w + chop.w);
    // A broad optical thickness field avoids lighting individual foam texels.
    float crest = smoothstep(-0.28, 1.85, input.world.y) *
        (0.29 + 0.71 * smoothstep(0.03, 0.39, swell.w + 0.42 * chop.w));
    float coverage = swell.z * 0.86 + chop.z + ripple.z * (0.23 + 1.3 * breakers);
    // Fade to the filtered cascade history before the local field ends or
    // becomes subpixel. Its two channels must be filtered with the same weights.
    float2 trailOffset = (p - TrailCenter.xy) / TrailExtent;
    float2 trail = FoamTrail.Sample(OceanSampler, 0.5 + trailOffset);
    float local = 1.0 - smoothstep(0.34, 0.48, length(trailOffset));
    local *= 1.0 - smoothstep(1.5, 4.0, footprint / OceanTrailSpacing);
    float age = trail.y / max(trail.x, 1e-4);
    float residual = local * trail.x;
    float fresh = BreakingFoam(compression) * (0.48 + 0.72 * crest);
    // The same breaker can feed both histories. Count its coverage only once.
    float mass = max(coverage, residual) + fresh;
    float aged = smoothstep(0.15, 1.8, age) * residual / max(mass, 1e-4);
    float foam = Whitecaps(p, footprint, mass, aged);
    float3 n = normalize(float3(-slope.x, 1.0, -slope.y));
    float3 bulkNormal = normalize(float3(-macroSlope.x, 1.0, -macroSlope.y));
    float variance = dot(ddx_fine(n), ddx_fine(n)) + dot(ddy_fine(n), ddy_fine(n));
    float roughness = 0.022 + 0.071 * (1.0 - dot(resolved, float3(0.25, 0.35, 0.4)));
    float alpha = sqrt(roughness * roughness + min(0.015, variance * 0.095));
    float visibility = WaveVisibility(p, input.world, distanceToEye);
    float cloudVisibility = 1.0;
    if (Simulation.z > 0.0)
    {
        float2 uv = (input.world.xz - Eye.xz) / ShadowExtent + 0.5;
        float shadow = CloudShadow.SampleLevel(CloudClamp, uv, 0);
        float fade = smoothstep(0.40, 0.50, max(abs(uv.x - 0.5), abs(uv.y - 0.5)));
        cloudVisibility = lerp(shadow, 1.0, fade);
    }
    float3 sunlight = SunTint(Sun) * Sun.w * cloudVisibility;
    float3 water = WaterColumn(p, v, n, crest, visibility, sunlight, footprint);

    float3 r = reflect(-v, n);
    float3 sky = SkyRadiance(r, true, Sun, Eye.y) * Optics.w;
    if (Simulation.z > 0.0 && r.y > 0.0)
    {
        float2 uv = 0.5 + 0.5 * r.xz / (1.0 + r.y);
        float4 cloud = CloudReflection.SampleLevel(CloudClamp, uv, 0);
        sky = sky * cloud.a + cloud.rgb;
    }
    float3 reflection = lerp(water * 0.65, sky, smoothstep(-0.035, 0.17, r.y));
    float fresnel = WaterFresnel(dot(n, v)) * (1.0 - alpha * 1.4);
    float glint = SunGlitter(n, v, alpha) * visibility;
    float3 radiance = lerp(water, reflection, fresnel) + sunlight * min(glint * 0.145, 16.0);

    float wrap = saturate(0.31 + 0.69 * dot(normalize(lerp(bulkNormal, n, 0.42)), Sun.xyz));
    float3 foamColor = float3(0.24, 0.34, 0.46) + sunlight * visibility * (0.13 + 0.76 * wrap);
    foamColor *= lerp(1.0, float3(0.65, 0.78, 0.84), aged);
    radiance = lerp(radiance, foamColor, foam);
    float haze = 1.0 - exp2(-distanceToEye * 0.00073 * Optics.z);
    return float4(lerp(radiance, HorizonRadiance(dot(-v, Sun.xyz), Sun) * Optics.w, haze), 1.0);
}
