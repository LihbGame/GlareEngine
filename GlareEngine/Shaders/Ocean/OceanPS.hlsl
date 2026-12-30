#include "OceanAtmosphere.hlsli"
#include "OceanFoam.hlsli"

Texture2D<float4> Displacement[3] : register(t0);
Texture2D<float4> Swell : register(t3);
Texture2D<float4> Chop : register(t4);
Texture2D<float4> Ripples : register(t5);
Texture2D<float4> Moments[3] : register(t6);
Texture2D<float4> PrevDisplacement[3] : register(t9);
Texture2D<float2> FoamTrail : register(t12);
Texture2D<float4> SkyEnv : register(t13);
Texture2D<float4> SkySH : register(t14);
Texture2D<float> CloudShadow : register(t15);
Texture2D<float4> FoamAtlas : register(t16);
Texture2D<float4> FoamNormalMap : register(t17);
SamplerState OceanSampler : register(s0);
SamplerState CloudClamp : register(s1);

static const float PiOcean = 3.14159265;
static const float SunAngularRadius = 0.00465; // ~0.266 deg solar half-angle

struct OceanPSOutput
{
    float4 color : SV_Target0;
    float2 motionVector : SV_Target1;
};

// Unpolarized dielectric Fresnel at an air/water interface.
float WaterFresnel(float cosine)
{
    const float eta = 1.333;
    float c = saturate(cosine);
    float t = sqrt(max(0.0, 1.0 - (1.0 - c * c) / (eta * eta)));
    float s = (c - eta * t) / (c + eta * t);
    float p = (eta * c - t) / (eta * c + t);
    return 0.5 * (s * s + p * p);
}

// Roughness-aware effective Fresnel (Bruneton 2010 / Ross 2005 style grazing attenuation).
float EffectiveWaterFresnel(float nv, float alphaEff)
{
    float c = saturate(nv);
    float exactF = WaterFresnel(c);
    float f0 = 0.0204;
    float roughF = f0 + (max(1.0 - alphaEff * 1.15, f0) - f0) * pow(1.0 - c, 5.0);
    return lerp(exactF, roughF, smoothstep(0.03, 0.36, alphaEff));
}

// Isotropic Smith-GGX (used for wet foam sheen).
float SunGlitterIso(float3 n, float3 v, float alpha)
{
    float3 h = v + Sun.xyz;
    h *= rsqrt(max(dot(h, h), 1e-7));
    float nv = max(dot(n, v), 0.001);
    float nl = saturate(dot(n, Sun.xyz));
    float nh = saturate(dot(n, h));
    float a2 = alpha * alpha;
    float3 nhCross = cross(n, h);
    float d = dot(nhCross, nhCross) + nh * nh * a2;
    float distribution = a2 / max(PiOcean * d * d, 1e-8);
    float masking = nl * sqrt(nv * nv * (1.0 - a2) + a2);
    float shadowing = nv * sqrt(nl * nl * (1.0 - a2) + a2);
    float visibility = 0.5 / max(masking + shadowing, 1e-5);
    return distribution * visibility * WaterFresnel(dot(v, h)) * nl;
}

// Anisotropic Smith height-correlated GGX driven by LEAN/LEADR slope covariance (Heitz 2014).
float AnisoSunGlitter(float3 n, float3 T, float3 B, float3 v, float ax, float ay)
{
    float nl = saturate(dot(n, Sun.xyz));
    if (nl <= 0.0)
        return 0.0;
    float3 h = v + Sun.xyz;
    h *= rsqrt(max(dot(h, h), 1e-7));
    float nh = max(dot(n, h), 1e-5);
    float nv = max(dot(n, v), 1e-4);

    float th = dot(T, h);
    float bh = dot(B, h);
    float tv = dot(T, v);
    float bv = dot(B, v);
    float tl = dot(T, Sun.xyz);
    float bl = dot(B, Sun.xyz);

    float invAx = 1.0 / max(ax, 1e-4);
    float invAy = 1.0 / max(ay, 1e-4);
    float d = (th * invAx) * (th * invAx) + (bh * invAy) * (bh * invAy) + nh * nh;
    float D = 1.0 / max(PiOcean * ax * ay * d * d, 1e-8);

    float lambdaV = nl * sqrt((ax * tv) * (ax * tv) + (ay * bv) * (ay * bv) + nv * nv);
    float lambdaL = nv * sqrt((ax * tl) * (ax * tl) + (ay * bl) * (ay * bl) + nl * nl);
    float V = 0.5 / max(lambdaV + lambdaL, 1e-5);
    return D * V * WaterFresnel(dot(v, h)) * nl;
}

float3 Hash32(int2 cell)
{
    uint2 u = asuint(cell);
    uint h0 = (u.x * 0x8da6b343u) ^ (u.y * 0xd8163841u);
    h0 = (h0 ^ (h0 >> 16)) * 0x7feb352du;
    h0 = (h0 ^ (h0 >> 15)) * 0x846ca68bu;
    uint h1 = (h0 ^ 0x91e10da5u) * 0x27d4eb2du;
    h1 ^= h1 >> 15;
    uint h2 = (h1 ^ 0x517cc1b7u) * 0x165667b1u;
    h2 ^= h2 >> 16;
    return float3(h0 >> 8, h1 >> 8, h2 >> 8) * (1.0 / 16777216.0);
}

// Procedural multi-scale microfacet sun glints (Deliot & Belcour EGSR 2023 / Chermain SIGGRAPH 2020).
// Evaluates smoothly animated capillary facets across two log-footprint octaves strictly inside
// the anisotropic glitter envelope to produce natural ocean diamond sparkles without popping.
float EvalGlintOctave(float2 pos, float scale, float2 targetSlope, float2 sigma, float aperture, float time)
{
    float2 q = pos * scale;
    int2 baseCell = int2(floor(q));
    float2 f = frac(q);
    float accum = 0.0;
    float invAp2 = 1.0 / max(aperture * aperture, 1e-6);

    [unroll]
    for (int y = 0; y <= 1; ++y)
    {
        [unroll]
        for (int x = 0; x <= 1; ++x)
        {
            int2 cell = baseCell + int2(x, y);
            float3 rnd = Hash32(cell);
            float2 center = float2(x, y) + 0.18 + 0.64 * rnd.xy;
            float2 dCell = f - center;
            float spatial = exp(-3.4 * dot(dCell, dCell));

            // Rayleigh-distributed microfacet slope orbiting smoothly with capillary wave phase.
            float angle = rnd.x * 6.2831853 + time * (2.2 + 2.8 * rnd.y);
            float radius = sqrt(-2.0 * log(max(rnd.z, 1e-3))) * 0.62;
            float sa, ca;
            sincos(angle, sa, ca);
            float2 facetSlope = float2(ca, sa) * radius * sigma;

            float2 slopeDiff = facetSlope - targetSlope;
            float match = exp(-0.5 * dot(slopeDiff, slopeDiff) * invAp2);
            accum += spatial * match;
        }
    }
    return accum;
}

float ProceduralSunGlints(float2 p, float3 n, float3 T, float3 B, float3 v,
                          float footprint, float ax, float ay, float gustMod)
{
    float strength = Appearance.x;
    if (strength <= 0.001)
        return 0.0;

    float nl = saturate(dot(n, Sun.xyz));
    float3 h = v + Sun.xyz;
    h *= rsqrt(max(dot(h, h), 1e-7));
    float nh = dot(n, h);
    if (nl <= 0.0 || nh <= 0.05)
        return 0.0;

    float2 targetSlope = float2(dot(T, h), dot(B, h)) / nh;
    float2 sigma = max(float2(ax, ay), 0.025) * 1.15;
    float2 normSlope = targetSlope / sigma;
    float mahal = dot(normSlope, normSlope);
    // Early-out outside the physical sun glitter path.
    if (mahal > 14.0)
        return 0.0;

    float envelope = exp(-0.32 * mahal);
    float distFade = smoothstep(0.012, 0.055, footprint) * (1.0 - smoothstep(1.8, 7.5, footprint));
    if (distFade <= 0.001)
        return 0.0;

    float logFoot = log2(max(footprint * 2.4, 0.015));
    float lod0 = floor(logFoot);
    float lodFrac = smoothstep(0.0, 1.0, frac(logFoot));
    float scale0 = exp2(-lod0) * 0.42;
    float scale1 = scale0 * 0.5;

    float2 driftA = p - Wind.xy * (Simulation.x * (0.28 * Wind.z));
    float2 driftB = float2(0.82 * p.x - 0.57 * p.y, 0.57 * p.x + 0.82 * p.y)
                  - Wind.xy * (Simulation.x * (0.19 * Wind.z));

    float aperture = lerp(0.020, 0.036, saturate(length(sigma) * 1.4));
    float g0 = EvalGlintOctave(driftA, scale0, targetSlope, sigma, aperture, Simulation.x);
    float g1 = EvalGlintOctave(driftB, scale1, targetSlope, sigma, aperture * 1.1, Simulation.x * 1.13);
    float glint = lerp(g0, g1, lodFrac);
    // Sharpen into crisp diamond-like peaks.
    glint = pow(saturate(glint), 1.65) * 9.5;
    return glint * envelope * distFade * WaterFresnel(dot(v, h)) * nl * strength * (0.72 + 0.38 * gustMod);
}

// Large-scale advected wind-gust patches ("cat's paws") modulating capillary roughness.
float WindGustModulation(float2 p)
{
    if (Appearance.y <= 0.001)
        return 1.0;
    float2 windDir = Wind.xy;
    float2 crossDir = float2(-windDir.y, windDir.x);
    float2 q = float2(dot(p, windDir), dot(p, crossDir));
    float2 advect = float2(Simulation.x * (0.48 * Wind.z), 0.0);
    float n0 = OceanNoise((q - advect) * float2(0.011, 0.021));
    float n1 = OceanNoise((q - advect * 0.72) * float2(0.029, 0.044) + float2(5.3, -2.7));
    float gust = smoothstep(0.18, 0.86, 0.65 * n0 + 0.35 * n1);
    return lerp(1.0, 0.42 + 1.22 * gust, Appearance.y);
}

// Sample prefiltered sky + cloud stereographic hemisphere with grazing zenith bending.
float3 SamplePrefilteredSky(float3 r, float alphaEff)
{
    float bend = saturate(alphaEff * 0.45 * (1.0 - saturate(r.y)));
    float3 rSky = normalize(lerp(r, float3(0.0, 1.0, 0.0), bend));
    float2 uv = 0.5 + 0.5 * rSky.xz / (1.0 + max(rSky.y, 0.0));
    float mip = clamp(log2(max(1.0, alphaEff * 85.0)), 0.0, 7.0);
    return SkyEnv.SampleLevel(CloudClamp, uv, mip).rgb * Optics.w;
}

// Trace the sunward wave profile in material coordinates, including horizontal chop.
float WaveVisibility(float2 p, float3 world, float distanceToEye)
{
    [branch]
    if (Sun.y > 0.83 || distanceToEye > 580.0)
        return 1.0;
    float2 heading = normalize(Sun.xz);
    float tangent = Sun.y / max(length(Sun.xz), 1e-4);
    float horizon = -1.0;
    [unroll]
    for (uint i = 0; i < 8; ++i)
    {
        float stepLength = 0.65 * exp2(0.98 * i);
        float2 q = p + heading * stepLength;
        float3 d = Displacement[0].SampleLevel(OceanSampler, OceanUV(q, 0), 0).xyz;
        float3 chop = Displacement[1].SampleLevel(OceanSampler, OceanUV(q, 1), 0).xyz;
        float2 delta = q - world.xz + d.xz + ToWorldXZ(chop.xz, 1);
        float height = d.y + chop.y - world.y - 0.055;
        horizon = max(horizon, height / max(0.18, dot(delta, heading)));
    }
    float blocked = smoothstep(tangent - 0.058, tangent + 0.048, horizon);
    return 1.0 - blocked * (1.0 - smoothstep(180.0, 580.0, distanceToEye))
                         * (1.0 - smoothstep(0.65, 0.83, Sun.y));
}

// 4-direction horizon ambient occlusion to sculpt wave troughs under overcast and sky light.
float WaveSkyAO(float2 p, float worldY, float distanceToEye)
{
    float distFade = 1.0 - smoothstep(180.0, 620.0, distanceToEye);
    if (distFade <= 0.001)
        return 1.0;
    float2 w = Wind.xy;
    float2 c = float2(-w.y, w.x);
    float radius = 8.5;
    float h0 = Displacement[0].SampleLevel(OceanSampler, OceanUV(p + w * radius, 0), 0).y;
    float h1 = Displacement[0].SampleLevel(OceanSampler, OceanUV(p - w * radius, 0), 0).y;
    float h2 = Displacement[0].SampleLevel(OceanSampler, OceanUV(p + c * radius, 0), 0).y;
    float h3 = Displacement[0].SampleLevel(OceanSampler, OceanUV(p - c * radius, 0), 0).y;
    float occ = (saturate((h0 - worldY) / radius) + saturate((h1 - worldY) / radius)
               + saturate((h2 - worldY) / radius) + saturate((h3 - worldY) / radius)) * 0.25;
    return lerp(1.0, saturate(1.0 - 1.05 * occ), distFade);
}

// Lightweight 4-step heightfield reflection march so troughs reflect nearby crests and whitecaps.
float4 TraceWaveSelfReflection(float2 p, float macroY, float3 r, float distanceToEye,
                               float3 sunlight, float3 skyAmbient, float3 extinction, float alphaEff)
{
    float distFade = 1.0 - smoothstep(140.0, 420.0, distanceToEye);
    if (r.y > 0.24 || distFade <= 0.001)
        return 0.0;

    static const float steps[4] = { 1.6, 4.0, 9.0, 18.0 };
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        float t = steps[i];
        float2 q = p + r.xz * t;
        float3 d0 = Displacement[0].SampleLevel(OceanSampler, OceanUV(q, 0), 0).xyz;
        float3 d1 = Displacement[1].SampleLevel(OceanSampler, OceanUV(q, 1), 0).xyz;
        float waveH = d0.y + d1.y;
        float rayY = macroY + 0.05 + r.y * t;
        if (rayY < waveH)
        {
            float4 s0 = Swell.SampleLevel(OceanSampler, OceanUV(q, 0), 1.5);
            float4 s1 = Chop.SampleLevel(OceanSampler, OceanUV(q, 1), 1.5);
            float2 hitSlope = ToWorldXZ(s0.xy, 0) + ToWorldXZ(s1.xy, 1);
            float3 hitN = normalize(float3(-hitSlope.x, 1.0, -hitSlope.y));
            float3 rBounce = reflect(r, hitN);
            rBounce.y = abs(rBounce.y) + 0.08;
            float3 bounceSky = SamplePrefilteredSky(normalize(rBounce), max(alphaEff, 0.14));

            float hitCrest = smoothstep(-0.15, 1.65, waveH) * (0.35 + 0.65 * smoothstep(0.05, 0.38, s0.w + 0.45 * s1.w));
            float3 hitSSS = sunlight * exp(-extinction * lerp(3.2, 0.9, hitCrest)) * hitCrest * 0.42 * Waves.w;
            float hitFoam = saturate((s0.z * 0.8 + s1.z + BreakingFoam(s0.w + s1.w)) * Optics.x);
            float3 hitFoamCol = skyAmbient * 0.72 + sunlight * (0.25 + 0.55 * saturate(dot(hitN, Sun.xyz)));

            float hitF = EffectiveWaterFresnel(dot(hitN, -r), max(alphaEff, 0.12));
            float3 hitColor = lerp(hitSSS + skyAmbient * float3(0.015, 0.055, 0.075), bounceSky, hitF);
            hitColor = lerp(hitColor, hitFoamCol, hitFoam * 0.85);
            float depthConfidence = smoothstep(0.0, 0.45, waveH - rayY);
            return float4(hitColor, distFade * depthConfidence * 0.92);
        }
    }
    return 0.0;
}

// Jerlov marine water optical presets (0 = Type I Open Ocean, 1 = Temperate, 2 = Coastal Emerald, 3 = Stormy Turbid).
void JerlovWaterOptics(float waterType, out float3 extinction, out float3 scatter)
{
    float t = clamp(waterType, 0.0, 3.0);
    const float3 ext0 = float3(0.45, 0.095, 0.048);
    const float3 ext1 = float3(0.48, 0.125, 0.072);
    const float3 ext2 = float3(0.52, 0.155, 0.155);
    const float3 ext3 = float3(0.62, 0.235, 0.275);

    const float3 sca0 = float3(0.0014, 0.0074, 0.0114);
    const float3 sca1 = float3(0.0020, 0.0102, 0.0102);
    const float3 sca2 = float3(0.0033, 0.0155, 0.0096);
    const float3 sca3 = float3(0.0062, 0.0175, 0.0118);

    if (t < 1.0)
    {
        extinction = lerp(ext0, ext1, t);
        scatter = lerp(sca0, sca1, t);
    }
    else if (t < 2.0)
    {
        extinction = lerp(ext1, ext2, t - 1.0);
        scatter = lerp(sca1, sca2, t - 1.0);
    }
    else
    {
        extinction = lerp(ext2, ext3, t - 2.0);
        scatter = lerp(sca2, sca3, t - 2.0);
    }
    extinction *= Eye.w;
}

// Dual-lobe Henyey-Greenstein approximating Petzold seawater scattering phase (normalized to isotropic = 1).
float SeawaterPhase(float cosTheta)
{
    const float g1 = 0.84;
    const float g2 = -0.18;
    float d1 = max(1.0 + g1 * g1 - 2.0 * g1 * cosTheta, 1e-3);
    float d2 = max(1.0 + g2 * g2 - 2.0 * g2 * cosTheta, 1e-3);
    float p1 = (1.0 - g1 * g1) * rsqrt(d1) / d1;
    float p2 = (1.0 - g2 * g2) * rsqrt(d2) / d2;
    return 0.62 * p1 + 0.38 * p2;
}

// March along the refracted ray through the wave heightfield to measure true geometric exit thickness.
float TraceCrestThickness(float2 p, float macroY, float3 ray, float distanceToEye, out float exitMask)
{
    exitMask = 0.0;
    float distFade = 1.0 - smoothstep(170.0, 460.0, distanceToEye);
    if (distFade <= 0.001 || ray.y < -0.78)
        return 14.0;

    static const float steps[4] = { 0.55, 1.45, 3.00, 5.80 };
    float prevT = 0.0;
    float prevClearance = -0.06;
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        float t = steps[i];
        float2 q = p + ray.xz * t;
        float3 d0 = Displacement[0].SampleLevel(OceanSampler, OceanUV(q, 0), 0).xyz;
        float3 d1 = Displacement[1].SampleLevel(OceanSampler, OceanUV(q, 1), 0).xyz;
        float waveH = d0.y + d1.y;
        float clearance = (macroY - 0.06 + ray.y * t) - waveH;
        if (clearance > 0.0)
        {
            float fracStep = saturate(-prevClearance / max(clearance - prevClearance, 1e-4));
            float exitDist = lerp(prevT, t, fracStep);
            exitMask = distFade * smoothstep(0.0, 0.22, clearance);
            return max(exitDist, 0.22);
        }
        prevT = t;
        prevClearance = clearance;
    }
    return 14.0;
}

float SubmergedBubbleField(float2 q, float localTrailWeight, float mipBias)
{
    float cascade = Chop.SampleLevel(OceanSampler, OceanUV(q, 1), mipBias).z
                  + 0.45 * Swell.SampleLevel(OceanSampler, OceanUV(q, 0), mipBias).z;
    if (localTrailWeight <= 0.0)
        return cascade;
    float2 offset = (q - TrailCenter.xy) / TrailExtent;
    float inBounds = 1.0 - smoothstep(0.34, 0.48, length(offset));
    float trail = FoamTrail.SampleLevel(OceanSampler, 0.5 + offset, 0.0).x;
    return max(cascade, localTrailWeight * inBounds * trail);
}

float3 WaterColumn(float2 p, float macroY, float3 v, float3 n, float crest, float sunVisibility,
                   float3 sunlight, float3 skyAmbient, float footprint, float localTrailWeight,
                   float distanceToEye, float3 extinction, float3 scatter)
{
    float3 ray = refract(-v, n, 1.0 / 1.333);
    float3 sunRay = refract(-Sun.xyz, float3(0, 1, 0), 1.0 / 1.333);
    float cosine = dot(ray, -sunRay); // Positive when viewing toward refracted sunlight
    float phase = SeawaterPhase(cosine);
    float forward = pow(saturate(dot(ray.xz, Sun.xz) * 1.45), 2.6);

    // Integrate direct in-scattering over a homogeneous deep column + Gordon multi-scattering albedo.
    float viewDepth = max(0.18, -ray.y);
    float sunDepth = max(0.25, -sunRay.y);
    float3 loss = extinction * (1.0 + viewDepth / sunDepth);
    float3 singleCol = scatter * (1.0 - exp(-loss * 40.0)) / loss;
    float3 singleAlbedo = scatter / max(extinction + scatter, 1e-5);
    float3 multiCol = singleCol * (1.0 + 1.45 * singleAlbedo);

    float3 water = multiCol * (skyAmbient * 1.05 +
        sunlight * (0.20 + 0.65 * sunVisibility) * (0.36 + 0.85 * Sun.y + 0.14 * min(phase, 4.5)));

    // Refract the view into three volumetric layers of entrained bubbles with upper-to-lower self-shadowing.
    float bubbleFade = 1.0 - smoothstep(0.08, 0.68, footprint);
    [branch]
    if (bubbleFade > 0.0 && Optics.x > 0.0)
    {
        float2 q0 = p + ray.xz * (0.28 / viewDepth);
        float2 q1 = p + ray.xz * (0.85 / viewDepth);
        float2 q2 = p + ray.xz * (1.75 / viewDepth);
        float m0 = SubmergedBubbleField(q0, localTrailWeight, 0.8);
        float m1 = SubmergedBubbleField(q1, localTrailWeight, 1.4);
        float m2 = SubmergedBubbleField(q2, localTrailWeight, 2.2);

        float fineMask = 1.0 - smoothstep(0.04, 0.26, footprint);
        float2 drift = FoamDrift() * Simulation.x;
        float2 bCoord = (q0 - drift) * Grid.w;
        float2 warp = float2(OceanNoise(bCoord * 0.9), -OceanNoise(bCoord * 1.1));
        float n0 = lerp(1.0, 0.58 + 0.70 * OceanNoise(bCoord * 2.5 + warp), fineMask);
        float n1 = lerp(1.0, 0.66 + 0.56 * OceanNoise((q1 - drift * 0.75) * (Grid.w * 1.35) + warp * 0.5), fineMask);
        float n2 = lerp(1.0, 0.74 + 0.42 * OceanNoise((q2 - drift * 0.50) * (Grid.w * 0.85)), fineMask);

        float b0 = saturate(Optics.x * m0 * n0) * bubbleFade;
        float b1 = saturate(Optics.x * m1 * n1) * bubbleFade;
        float b2 = saturate(Optics.x * m2 * n2) * bubbleFade;

        // Upper entrained bubbles shadow deeper bubble plumes for stronger 3D depth.
        float sh1 = 1.0 - 0.45 * b0;
        float sh2 = sh1 * (1.0 - 0.42 * b1);

        float3 bubbleLight = skyAmbient * 0.58 + sunlight * (0.28 + 0.72 * sunVisibility);
        float pathFactor = 1.0 / viewDepth + 0.65 / sunDepth;
        float3 tint0 = exp(-extinction * (0.34 * pathFactor));
        float3 tint1 = exp(-extinction * (0.98 * pathFactor));
        float3 tint2 = exp(-extinction * (1.95 * pathFactor));
        float3 bubbleAlbedo = float3(0.045, 0.175, 0.205);
        water += bubbleLight * bubbleAlbedo * (b0 * tint0 * 0.78
                                             + b1 * tint1 * sh1 * 0.54
                                             + b2 * tint2 * sh2 * 0.36);
    }

    // Physical directional crest transmission via heightfield exit distance + analytical far fallback.
    float exitMask;
    float exitDist = TraceCrestThickness(p, macroY, ray, distanceToEye, exitMask);
    float3 dirThrough = exp(-extinction * exitDist);
    float3 backSky = SamplePrefilteredSky(normalize(float3(ray.x, abs(ray.y) + 0.12, ray.z)), 0.35);
    float lee = saturate(0.54 - 1.75 * dot(n, Sun.xyz));
    float3 directBacklit = (sunlight * (0.28 + 1.15 * forward) * (0.45 + 0.85 * lee) + backSky * 0.42)
                         * dirThrough * float3(0.14, 0.78, 0.88) * exitMask;

    // Smooth analytical crest in-scattering covers side-lit crests and distant waves beyond march range.
    float approxThickness = lerp(14.5, 0.85, crest) / max(0.35, viewDepth);
    float3 approxThrough = exp(-extinction * approxThickness);
    float approxWeight = crest * (0.20 + 0.80 * forward) * (0.36 + lee) * (1.0 - 0.62 * exitMask);
    float3 approxSSS = sunlight * float3(0.045, 0.54, 0.72) * approxThrough * approxWeight;

    water += (directBacklit + approxSSS) * Waves.w;
    return water;
}

OceanPSOutput main(OceanVertex input)
{
    float2 p = input.baseXZ;
    float3 viewDelta = Eye.xyz - input.world;
    float distanceToEye = max(length(viewDelta), 1e-4);
    float3 v = viewDelta / distanceToEye;
    float2 dx = ddx_fine(p);
    float2 dy = ddy_fine(p);
    float footprint = max(length(dx), length(dy));

    // Sample full 10-mip surface mean and LEAN 2nd-order slope moments across all 3 cascades.
    float2 uv0 = OceanUV(p, 0);
    float2 uv1 = OceanUV(p, 1);
    float2 uv2 = OceanUV(p, 2);

    float4 swell = Swell.Sample(OceanSampler, uv0);
    float4 chop = Chop.Sample(OceanSampler, uv1);
    float4 ripple = Ripples.Sample(OceanSampler, uv2);

    float3 mom0 = Moments[0].Sample(OceanSampler, uv0).xyz;
    float3 mom1 = Moments[1].Sample(OceanSampler, uv1).xyz;
    float3 mom2 = Moments[2].Sample(OceanSampler, uv2).xyz;

    // Sub-pixel slope covariance for each cascade: Sigma_c = E[s*s^T] - E[s]*E[s]^T.
    float3 covLocal0 = float3(max(0.0, mom0.x - swell.x * swell.x),
                              max(0.0, mom0.y - swell.y * swell.y),
                              mom0.z - swell.x * swell.y);
    float3 covLocal1 = float3(max(0.0, mom1.x - chop.x * chop.x),
                              max(0.0, mom1.y - chop.y * chop.y),
                              mom1.z - chop.x * chop.y);
    float3 covLocal2 = float3(max(0.0, mom2.x - ripple.x * ripple.x),
                              max(0.0, mom2.y - ripple.y * ripple.y),
                              mom2.z - ripple.x * ripple.y);

    float maxC0 = sqrt(covLocal0.x * covLocal0.y);
    float maxC1 = sqrt(covLocal1.x * covLocal1.y);
    float maxC2 = sqrt(covLocal2.x * covLocal2.y);
    covLocal0.z = clamp(covLocal0.z, -maxC0, maxC0);
    covLocal1.z = clamp(covLocal1.z, -maxC1, maxC1);
    covLocal2.z = clamp(covLocal2.z, -maxC2, maxC2);

    float3 covWorld = CovarianceToWorld(covLocal0, 0)
                    + CovarianceToWorld(covLocal1, 1)
                    + CovarianceToWorld(covLocal2, 2);

    float2 macroSlope = ToWorldXZ(swell.xy, 0) + ToWorldXZ(chop.xy, 1);
    float2 slope = macroSlope + ToWorldXZ(ripple.xy, 2);

    // Wind-gust "cat's paws" modulate both resolved capillary ripples and unresolved micro-roughness.
    float gustMod = WindGustModulation(p);
    float capResolved = 1.0 - smoothstep(0.015, 0.088, footprint);
    if (capResolved > 0.001 && Optics.y > 0.001)
    {
        // Two counter-angled dispersive capillary layers avoid rigid conveyor-belt scrolling.
        float2 pRotA = float2(0.927 * p.x - 0.375 * p.y, 0.375 * p.x + 0.927 * p.y);
        float2 pRotB = float2(0.906 * p.x + 0.423 * p.y, -0.423 * p.x + 0.906 * p.y);
        float2 capUVA = OceanUV(pRotA * 3.45 - Wind.xy * (Simulation.x * 1.18), 1) * (Lengths.y / Lengths.z);
        float2 capUVB = OceanUV(pRotB * 5.15 - Wind.xy * (Simulation.x * 0.84) + float2(13.7, -9.2), 2) * 1.15;
        float2 capA = Ripples.Sample(OceanSampler, capUVA).xy;
        float2 capB = Ripples.Sample(OceanSampler, capUVB).xy;
        float2 capSlope = 0.24 * ToWorldXZ(capA, 1) + 0.16 * ToWorldXZ(capB, 2);
        slope += capSlope * (Optics.y * gustMod * capResolved);
    }

    // Add wind-aligned sub-centimeter capillary slope covariance (Cox-Munk tail), modulated by cat's paws.
    float unresolvedCap = (1.0 - capResolved) * saturate(Optics.y) + 0.22;
    float windFactor = saturate(Wind.z / 12.0);
    float capVarU = 0.0046 * windFactor * unresolvedCap * gustMod;
    float capVarC = 0.0026 * windFactor * unresolvedCap * gustMod;
    float2 wDir = Wind.xy;
    float wx2 = wDir.x * wDir.x;
    float wy2 = wDir.y * wDir.y;
    float wxy = wDir.x * wDir.y;
    covWorld += float3(
        wx2 * capVarU + wy2 * capVarC,
        wy2 * capVarU + wx2 * capVarC,
        wxy * (capVarU - capVarC));

    float compression = swell.w + chop.w + ripple.w;
    float breakers = smoothstep(0.10, 0.37, swell.w + chop.w);
    float crest = smoothstep(-0.28, 1.85, input.world.y) *
        (0.29 + 0.71 * smoothstep(0.03, 0.39, swell.w + 0.42 * chop.w));
    float coverage = swell.z * 0.55 + chop.z * 0.70 + ripple.z * (0.28 + 1.25 * breakers);

    float2 trailOffset = (p - TrailCenter.xy) / TrailExtent;
    float2 trail = FoamTrail.Sample(OceanSampler, 0.5 + trailOffset);
    float trailFootprintFade = 1.0 - smoothstep(1.5, 4.5, footprint / OceanTrailSpacing);
    float local = (1.0 - smoothstep(0.36, 0.48, length(trailOffset))) * trailFootprintFade;
    float age = trail.y / max(trail.x, 1e-4);
    float residual = local * trail.x;

    // Concentrate dense breaking whitewater strongly on elevated steep wave crests.
    float crestElev = smoothstep(-0.08, 1.45, input.world.y);
    float crestBreak = smoothstep(Waves.y - 0.03, Waves.y + 0.21, swell.w * 1.15 + chop.w * 1.05 + ripple.w * 0.65)
                     * smoothstep(2.0, 10.0, Wind.z);
    float crestCore = saturate(crestBreak * (0.38 + 1.12 * crestElev) + BreakingFoam(compression) * (0.55 + 0.90 * crestElev));
    float fresh = BreakingFoam(compression) * (0.65 + 0.95 * crest) + crestCore * 0.85;

    // Keep dense foam concentrated on crests while trailing wakes stay compact and streaky.
    float mass = max(coverage * (1.0 - 0.45 * local), residual) + fresh;
    float aged = smoothstep(0.08, 0.95, age) * residual / max(mass, 1e-4);
    float3 n = normalize(float3(-slope.x, 1.0, -slope.y));
    float3 bulkNormal = normalize(float3(-macroSlope.x, 1.0, -macroSlope.y));

    OceanFoamSample foamSample = EvaluateAtlasWhitecaps(
        FoamAtlas, FoamNormalMap, OceanSampler, p, dx, dy, v, n, macroSlope, footprint, mass, crestCore, aged);
    float foam = foamSample.coverage;
    float foamThickness = foamSample.thickness;
    float3 foamNormal = foamSample.normalW;

    // Analytic 2x2 eigendecomposition of world LEAN slope covariance -> anisotropic GGX frame.
    float halfTrace = 0.5 * (covWorld.x + covWorld.y);
    float halfDiff = 0.5 * (covWorld.x - covWorld.y);
    float disc = sqrt(halfDiff * halfDiff + covWorld.z * covWorld.z);
    float lam1 = max(0.0, halfTrace + disc);
    float lam2 = max(0.0, halfTrace - disc);
    float eigenAngle = (disc > 1e-7) ? 0.5 * atan2(2.0 * covWorld.z, covWorld.x - covWorld.y)
                                     : atan2(Wind.y, Wind.x);
    float2 majorXZ;
    sincos(eigenAngle, majorXZ.y, majorXZ.x);
    float3 T = float3(majorXZ.x, 0.0, majorXZ.y);
    T = normalize(T - n * dot(T, n));
    float3 B = cross(n, T);

    // Fold screen-space macro curvature variance + finite sun disc angular radius into GGX roughness.
    float geomVar = min(0.014, (dot(ddx_fine(n), ddx_fine(n)) + dot(ddy_fine(n), ddy_fine(n))) * 0.085);
    float baseA2 = 0.018 * 0.018 + SunAngularRadius * SunAngularRadius + geomVar;
    float ax = sqrt(clamp(1.65 * lam1 + baseA2, 0.018 * 0.018, 0.82 * 0.82));
    float ay = sqrt(clamp(1.65 * lam2 + baseA2, 0.018 * 0.018, 0.82 * 0.82));
    float alphaEff = sqrt(0.5 * (ax * ax + ay * ay));

    float visibility = WaveVisibility(p, input.world, distanceToEye);
    float macroY = Displacement[0].SampleLevel(OceanSampler, uv0, 0).y
                 + Displacement[1].SampleLevel(OceanSampler, uv1, 0).y;
    float skyAO = WaveSkyAO(p, macroY, distanceToEye);
    float cloudVisibility = 1.0;
    if (Simulation.z > 0.0)
    {
        float2 uv = (input.world.xz - Eye.xz) / ShadowExtent + 0.5;
        float shadow = CloudShadow.SampleLevel(CloudClamp, uv, 0);
        float fade = smoothstep(0.40, 0.50, max(abs(uv.x - 0.5), abs(uv.y - 0.5)));
        cloudVisibility = lerp(shadow, 1.0, fade);
    }

    float3 sunlight = SunTint(Sun) * Sun.w * cloudVisibility;
    float ambientScale = 1.65 * lerp(0.76, 1.0, cloudVisibility) * Optics.w;
    float3 waterSkyAmbient = EvaluateSkySH(SkySH, n) * (ambientScale * skyAO);

    float3 extinction, scatter;
    JerlovWaterOptics(Appearance.z, extinction, scatter);

    float3 water = WaterColumn(p, macroY, v, n, crest, visibility, sunlight, waterSkyAmbient,
                               footprint, trailFootprintFade, distanceToEye, extinction, scatter);

    // Prefiltered rough sky+cloud reflection + 2nd-bounce wave self-reflection.
    float3 r = reflect(-v, n);
    float3 skyRefl = SamplePrefilteredSky(r, alphaEff);
    float4 selfRefl = TraceWaveSelfReflection(p, macroY, r, distanceToEye,
                                              sunlight, waterSkyAmbient, extinction, alphaEff);
    // Multiple-scattering fallback for downward microfacet rays avoids harsh dark trough bands.
    float3 upBounce = SamplePrefilteredSky(normalize(float3(r.x, abs(r.y) + 0.35, r.z)), max(alphaEff, 0.25));
    float3 multiscatterBounce = water * 0.72 + upBounce * 0.22;
    float3 reflection = lerp(multiscatterBounce, skyRefl, smoothstep(-0.18, 0.04, r.y));
    reflection = lerp(reflection, selfRefl.rgb, selfRefl.a);

    float fresnel = EffectiveWaterFresnel(dot(n, v), alphaEff);
    float anisoSpec = AnisoSunGlitter(n, T, B, v, ax, ay) * visibility;
    float sparkleGlint = ProceduralSunGlints(p, n, T, B, v, footprint, ax, ay, gustMod) * visibility * (1.0 - foam);
    float3 specular = sunlight * (min(anisoSpec * 0.145, 18.0) + min(sparkleGlint * 0.12, 22.0));
    float3 radiance = lerp(water, reflection, fresnel) + specular;

    // Subtle contact darkening beneath thick foam pillows grounds 3D whitecaps on the water.
    float foamRimAO = 1.0 - 0.24 * smoothstep(0.05, 0.50, foamThickness);
    radiance *= foamRimAO;

    // Physically-based sea-foam shading using baked analytic bubble normals, cavity AO,
    // cyan underwater subsurface bleed in shadowed crevices, and wet micro-bubble specular glints.
    float3 foamShadeNormal = normalize(lerp(bulkNormal, foamNormal, 0.86));
    float nlFoam = dot(foamShadeNormal, Sun.xyz);
    float wrap = saturate((nlFoam + 0.32) / 1.32);
    float foamAO = foamSample.cavityAO;
    float3 foamSkyAmbient = EvaluateSkySH(SkySH, foamShadeNormal)
                          * (ambientScale * lerp(0.84, 1.0, skyAO) * 0.90 * foamAO);

    // Shadowed foam crevices pick up scattered cyan-blue light from the water beneath instead of flat grey.
    float3 waterBleedTint = lerp(float3(0.60, 0.86, 0.93), float3(1.0, 1.0, 1.0), saturate(wrap * 0.82 + 0.28 * foamThickness));
    float viewSun = saturate(dot(-v, Sun.xyz));
    float foamBacklit = crest * (0.22 + 0.78 * viewSun * viewSun) * saturate(0.58 - nlFoam) * (0.40 + 0.60 * foamThickness);
    float3 foamAlbedo = lerp(float3(0.96, 0.98, 0.99), float3(0.76, 0.87, 0.91), aged * 0.65);

    float3 foamColor = (foamSkyAmbient * waterBleedTint
        + sunlight * visibility * (0.14 + 0.86 * wrap) * lerp(0.70, 1.0, foamAO)
        + sunlight * float3(0.18, 0.44, 0.48) * foamBacklit * Waves.w) * foamAlbedo;

    // Wet bubble domes catch sharp glistening specular highlights and subtle sky sheen.
    float bubbleRoughness = lerp(0.28, 0.13, foamSample.bubbleCrown * (1.0 - 0.50 * aged));
    float foamGlint = SunGlitterIso(foamNormal, v, bubbleRoughness) * visibility;
    float wetFresnel = WaterFresnel(dot(foamNormal, v)) * (0.15 + 0.16 * foamSample.bubbleCrown) * (1.0 - 0.45 * aged);
    foamColor += reflection * wetFresnel + sunlight * min(foamGlint * (0.048 + 0.072 * foamSample.bubbleCrown), 3.8);

    // Composite a wet turquoise-white aerated skirt beneath crisp lace webs so foam melts
    // organically into the ocean surface instead of reading as dry white cutouts.
    if (foamSample.wetVeil > 0.001)
    {
        float3 aeratedColor = lerp(water * 1.45 + (waterSkyAmbient + sunlight * 0.55) * float3(0.06, 0.16, 0.19),
                                   foamColor * float3(0.78, 0.92, 0.96), 0.52);
        radiance = lerp(radiance, aeratedColor, foamSample.wetVeil);
    }

    // Thin wet foam webs stay partially translucent to the glowing water underneath; thick pillows turn opaque.
    float opticalAlpha = foam * lerp(0.78, 1.0, smoothstep(0.08, 0.50, foamThickness));
    radiance = lerp(radiance, foamColor, opticalAlpha);

    // Above the marine haze layer, use the same finite air path as the clouds.
    float aerialWeight = smoothstep(40.0, 900.0, Eye.y);
    float mu = dot(-v, Sun.xyz);
    float3 surface = radiance;
    if (aerialWeight < 1.0)
    {
        float haze = 1.0 - exp2(-distanceToEye * 0.00073 * Optics.z);
        surface = lerp(radiance, HorizonRadiance(mu, Sun) * Optics.w, haze);
    }
    if (aerialWeight > 0.0)
    {
        float3 transmission;
        float3 air = IntegrateAir(-v.y, mu, Eye.y * 0.001, distanceToEye * 0.001 * Optics.z,
                                  Sun, 8, transmission);
        float unresolved = smoothstep(800.0, 4000.0, Eye.y) * smoothstep(0.4, 2.5, footprint);
        float3 meanWater = OpenWater(Sun) * (0.58 + 0.42 * cloudVisibility);
        float3 aerial = lerp(radiance, meanWater, 0.88 * unresolved) * transmission + air * Optics.w;

        // Match the background behind the outer rings of the finite ocean mesh.
        float edge = smoothstep(0.65 * Grid.z, Grid.z, length(viewDelta.xz));
        if (edge > 0.0)
            aerial = lerp(aerial, OceanBackground(-v, Sun, Eye.y) * Optics.w, edge);
        surface = lerp(surface, aerial, aerialWeight);
    }

    // Exact per-pixel motion vector (camera + wave displacement) with jitter cancellation for DLAA/DLSS/FSR.
    float2 cancelJitter = Jitter.zw - Jitter.xy;
    float2 mv = (abs(input.curClip.w) > 1e-5 && abs(input.prevClip.w) > 1e-5)
        ? ((((input.prevClip.xy / input.prevClip.w) - (input.curClip.xy / input.curClip.w)) - cancelJitter) * float2(0.5, -0.5))
        : float2(0.0, 0.0);

    OceanPSOutput output;
    output.color = float4(surface, 1.0);
    output.motionVector = clamp(mv, -2.0, 2.0);
    return output;
}
