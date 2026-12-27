#include "OceanAtmosphere.hlsli"
#include "OceanFoam.hlsli"

cbuffer LakeConstants : register(b1)
{
    float4 LakePlane;   // x = waterLevel, y = refractionStrength, z = causticsStrength, w = ssrStrength
    float4 LakeShore;   // x = shoreFoamStrength, y = shoreFoamWidth, z = wetBandHeight, w = reverseZ
    float4 LakeScreen;  // xy = invRenderTargetSize, z = nearZ, w = farZ
    float4 LakeOptics;  // rgb = water scatter tint, w = waveDampDepth
};

Texture2D<float4> Displacement[3] : register(t0);
Texture2D<float4> Swell : register(t3);
Texture2D<float4> Chop : register(t4);
Texture2D<float4> Ripples : register(t5);
Texture2D<float4> SceneColor : register(t6);
Texture2D<float> SceneDepth : register(t7);
Texture2D<float4> CloudReflection : register(t8);
Texture2D<float> CloudShadow : register(t9);
SamplerState OceanSampler : register(s0);
SamplerState LinearClamp : register(s1);
SamplerState PointClamp : register(s2);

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
    float3 nhCross = cross(n, h);
    float d = dot(nhCross, nhCross) + nh * nh * a2;
    float distribution = a2 / max(3.141593 * d * d, 1e-8);
    float masking = nl * sqrt(nv * nv * (1.0 - a2) + a2);
    float shadowing = nv * sqrt(nl * nl * (1.0 - a2) + a2);
    float visibility = 0.5 / max(masking + shadowing, 1e-5);
    return distribution * visibility * WaterFresnel(dot(v, h)) * nl;
}

float3 SkyAmbient(float cloudVisibility)
{
    float3 zenith = SkyZenith.rgb;
    float3 sunward = SkySunward.rgb;
    float3 antiSun = SkyAntiSun.rgb;
    float3 left = SkyCross.rgb;
    float3 right = SkyCross.rgb;

    if (Simulation.z > 0.0)
    {
        const float ringRadius = 0.5 * 0.97549987 / (1.0 + 0.22);
        float2 sunDir = Sun.xz;
        float horizLen = length(sunDir);
        sunDir = horizLen > 1e-4 ? (sunDir / horizLen) : float2(0.0, 1.0);
        float2 crossDir = float2(-sunDir.y, sunDir.x);

        float4 cZ = CloudReflection.SampleLevel(LinearClamp, float2(0.5, 0.5), 0);
        float4 cS = CloudReflection.SampleLevel(LinearClamp, 0.5 + sunDir * ringRadius, 0);
        float4 cA = CloudReflection.SampleLevel(LinearClamp, 0.5 - sunDir * ringRadius, 0);
        float4 cL = CloudReflection.SampleLevel(LinearClamp, 0.5 + crossDir * ringRadius, 0);
        float4 cR = CloudReflection.SampleLevel(LinearClamp, 0.5 - crossDir * ringRadius, 0);

        cZ.rgb /= 1.0 + 0.12 * max(cZ.r, max(cZ.g, cZ.b));
        cS.rgb /= 1.0 + 0.12 * max(cS.r, max(cS.g, cS.b));
        cA.rgb /= 1.0 + 0.12 * max(cA.r, max(cA.g, cA.b));
        cL.rgb /= 1.0 + 0.12 * max(cL.r, max(cL.g, cL.b));
        cR.rgb /= 1.0 + 0.12 * max(cR.r, max(cR.g, cR.b));

        zenith = zenith * cZ.a + cZ.rgb;
        sunward = sunward * cS.a + cS.rgb;
        antiSun = antiSun * cA.a + cA.rgb;
        left = left * cL.a + cL.rgb;
        right = right * cR.a + cR.rgb;
    }

    float3 hemisphere = 0.34 * zenith + 0.165 * (sunward + antiSun + left + right);
    return hemisphere * (1.65 * lerp(0.76, 1.0, cloudVisibility));
}

float3 ReconstructWorld(float2 uv, float rawZ)
{
    float2 ndc = uv * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float4 worldH = mul(float4(ndc, rawZ, 1.0), InvViewProj);
    return worldH.xyz / max(abs(worldH.w), 1e-6);
}

// Dual-layer Voronoi ridge interference approximates sunlight caustics on shallow lakebeds.
float LakeCaustics(float2 p, float t)
{
    float2 driftA = Wind.xy * (t * 0.38) + float2(t * 0.11, -t * 0.08);
    float2 driftB = -Wind.yx * (t * 0.29) + float2(-t * 0.07, t * 0.13);
    float a = FoamWalls(p * 0.42 + driftA, 0.06);
    float b = FoamWalls(p * 0.61 + driftB, 0.06);
    return saturate(a * 0.65 + b * 0.65 + a * b * 0.9);
}

// Lightweight screen-space ray march to reflect surrounding mountain terrain in the lake.
float4 TraceMountainSSR(float3 origin, float3 r, float2 pixelPos, float clearZ, float alpha)
{
    if (LakePlane.w <= 0.01 || r.y < -0.15)
        return 0.0;

    float roughFade = 1.0 - smoothstep(0.08, 0.32, alpha);
    if (roughFade <= 0.01)
        return 0.0;

    float dither = frac(52.9829189 * frac(dot(pixelPos, float2(0.06711056, 0.00583715))));
    float prevT = 0.0;
    [loop]
    for (int i = 0; i < 16; ++i)
    {
        float u = (i + 0.35 + 0.65 * dither) / 16.0;
        float t = 2.0 + 920.0 * u * u * u;
        float3 samplePos = origin + r * t;
        float4 clip = mul(float4(samplePos, 1.0), ViewProj);
        if (clip.w <= 0.0)
            break;

        float2 uv = (clip.xy / clip.w) * float2(0.5, -0.5) + 0.5;
        if (any(uv <= 0.0) || any(uv >= 1.0))
            break;

        float rawZ = SceneDepth.SampleLevel(PointClamp, uv, 0);
        if (abs(rawZ - clearZ) > 1e-6)
        {
            float3 hitWorld = ReconstructWorld(uv, rawZ);
            // Match when the reflection ray dips below visible terrain above the lake plane.
            float thickness = max(2.0, t * 0.24);
            if (hitWorld.y >= origin.y - 0.5 && samplePos.y <= hitWorld.y && (hitWorld.y - samplePos.y) < thickness)
            {
                // Two binary refinement steps tighten the reflection contact against terrain ridges.
                float lo = prevT;
                float hi = t;
                float2 bestUV = uv;
                [unroll]
                for (int b = 0; b < 2; ++b)
                {
                    float mid = 0.5 * (lo + hi);
                    float3 midPos = origin + r * mid;
                    float4 midClip = mul(float4(midPos, 1.0), ViewProj);
                    float2 midUV = (midClip.xy / max(midClip.w, 1e-5)) * float2(0.5, -0.5) + 0.5;
                    float midRawZ = SceneDepth.SampleLevel(PointClamp, saturate(midUV), 0);
                    if (abs(midRawZ - clearZ) > 1e-6)
                    {
                        float3 midHit = ReconstructWorld(saturate(midUV), midRawZ);
                        if (midPos.y <= midHit.y)
                        {
                            hi = mid;
                            bestUV = saturate(midUV);
                        }
                        else
                        {
                            lo = mid;
                        }
                    }
                    else
                    {
                        lo = mid;
                    }
                }
                float2 border = smoothstep(0.0, 0.09, bestUV) * smoothstep(0.0, 0.09, 1.0 - bestUV);
                float distFade = 1.0 - smoothstep(600.0, 920.0, hi);
                float weight = border.x * border.y * distFade * roughFade * LakePlane.w;
                float3 hitColor = SceneColor.SampleLevel(LinearClamp, bestUV, 0).rgb;
                return float4(hitColor, weight);
            }
        }
        prevT = t;
    }
    return 0.0;
}

float4 main(OceanVertex input) : SV_Target
{
    float2 p = input.baseXZ;
    float2 screenUV = input.position.xy * LakeScreen.xy;
    float clearZ = LakeShore.w > 0.5 ? 0.0 : 1.0;

    // Reconstruct terrain depth directly beneath this lake surface pixel.
    float rawDepth = SceneDepth.SampleLevel(PointClamp, screenUV, 0);
    bool hasBed = abs(rawDepth - clearZ) > 1e-6;
    float3 bedWorld = input.world - float3(0.0, 60.0, 0.0);
    float verticalDepth = 60.0;
    float rayDepth = 80.0;
    if (hasBed)
    {
        bedWorld = ReconstructWorld(screenUV, rawDepth);
        verticalDepth = max(0.0, input.world.y - bedWorld.y);
        rayDepth = max(0.0, length(bedWorld - input.world));
    }

    float3 viewDelta = Eye.xyz - input.world;
    float distanceToEye = max(length(viewDelta), 1e-4);
    float3 v = viewDelta / distanceToEye;
    float2 dx = ddx_fine(p);
    float2 dy = ddy_fine(p);
    float footprint = max(length(dx), length(dy));

    float area = abs(dx.x * dy.y - dx.y * dy.x);
    float filteredWidth = max(sqrt(area), 0.67 * footprint);
    float3 resolved = 1.0 - smoothstep(6.0, 19.0, filteredWidth * OceanResolution / Lengths.xyz);
    float4 swell = Swell.Sample(OceanSampler, OceanUV(p, 0)) * resolved.x;
    float4 chop = Chop.Sample(OceanSampler, OceanUV(p, 1)) * resolved.y;
    float4 ripple = Ripples.Sample(OceanSampler, OceanUV(p, 2)) * resolved.z;

    // Dampen surface slopes smoothly in very shallow water so waves lap cleanly onto shores.
    float shoreDamp = lerp(0.28, 1.0, smoothstep(0.0, max(LakeOptics.w, 0.25), verticalDepth));
    float2 macroSlope = (ToWorldXZ(swell.xy, 0) + ToWorldXZ(chop.xy, 1)) * shoreDamp;
    float2 slope = macroSlope + ToWorldXZ(ripple.xy, 2) * shoreDamp;

    float2 capillaryUV = OceanUV(p * 3.4 - Wind.xy * (Simulation.x * 0.92), 1) * (Lengths.y / Lengths.z);
    float2 capillary = Ripples.Sample(OceanSampler, capillaryUV).xy;
    slope += 0.28 * Optics.y * shoreDamp * ToWorldXZ(capillary, 1) * (1.0 - smoothstep(0.014, 0.065, footprint));

    float3 n = normalize(float3(-slope.x, 1.0, -slope.y));
    float3 bulkNormal = normalize(float3(-macroSlope.x, 1.0, -macroSlope.y));

    // Shoreline foam: waterline contact collar + animated shallow lapping wave bands + open wind chop.
    float shoreWidth = max(LakeShore.y, 0.25);
    float shoreBand = 1.0 - smoothstep(0.0, shoreWidth, verticalDepth);
    float collar = 1.0 - smoothstep(0.015, 0.42, verticalDepth);
    float shoreNoiseA = OceanNoise(p * 0.14) - 0.5;
    float shoreNoiseB = OceanNoise(p * 0.41 + float2(7.1, 3.3)) - 0.5;
    float lapPhase = verticalDepth * (3.1 / shoreWidth) - Simulation.x * 0.68
                   + shoreNoiseA * 1.45 + shoreNoiseB * 0.55;
    float lapRing = pow(0.5 + 0.5 * sin(lapPhase * 6.283185), 3.0);
    float shoreLapping = shoreBand * shoreBand * lapRing * (0.55 + 0.45 * saturate(0.55 + shoreNoiseA * 1.7));
    float shoreMass = LakeShore.x * (collar * 0.95 + shoreLapping * 0.88) * smoothstep(0.0, 0.045, verticalDepth);

    float compression = swell.w + chop.w + ripple.w;
    float openCoverage = swell.z * 0.72 + chop.z * 0.85 + ripple.z * 0.30;
    float openFresh = BreakingFoam(compression) * 0.65;
    float mass = max(openCoverage + openFresh, shoreMass);
    float aged = saturate(shoreBand * 0.42 * (1.0 - collar));

    float2 whitecap = Whitecaps(p, footprint, mass, aged);
    float foam = whitecap.x;
    float foamHeight = whitecap.y;

    // Screen-space foam micro-normals evaluated outside dynamic branches.
    float3 dpdx = ddx_fine(input.world);
    float3 dpdy = ddy_fine(input.world);
    float dhdx = ddx_fine(foamHeight);
    float dhdy = ddy_fine(foamHeight);
    float3 r1 = cross(dpdy, n);
    float3 r2 = cross(n, dpdx);
    float det = dot(dpdx, r1);
    float3 foamNormal = n;
    if (abs(det) > 1e-6 && foamHeight > 1e-4)
    {
        float3 surfGrad = (sign(det) * (dhdx * r1 + dhdy * r2)) / abs(det);
        float bumpWeight = (0.036 / max(Grid.w, 0.5)) * smoothstep(0.06, 0.28, dot(n, v))
                         * (1.0 - smoothstep(0.06, 0.24, footprint * Grid.w));
        float3 grad = surfGrad * bumpWeight;
        float gradLen = length(grad);
        grad *= min(1.0, 0.68 / max(gradLen, 1e-5));
        foamNormal = normalize(n - grad);
    }

    float variance = dot(ddx_fine(n), ddx_fine(n)) + dot(ddy_fine(n), ddy_fine(n));
    float roughness = 0.016 + 0.058 * (1.0 - dot(resolved, float3(0.25, 0.35, 0.4)));
    float alpha = sqrt(roughness * roughness + min(0.012, variance * 0.085));

    float cloudVisibility = 1.0;
    if (Simulation.z > 0.0)
    {
        float2 uv = (input.world.xz - Eye.xz) / ShadowExtent + 0.5;
        float shadow = CloudShadow.SampleLevel(LinearClamp, uv, 0);
        float fade = smoothstep(0.40, 0.50, max(abs(uv.x - 0.5), abs(uv.y - 0.5)));
        cloudVisibility = lerp(shadow, 1.0, fade);
    }
    float3 sunlight = SunTint(Sun) * Sun.w * cloudVisibility;
    float3 skyAmbient = SkyAmbient(cloudVisibility);

    // Depth-guarded screen-space refraction of the submerged terrain lakebed.
    float2 borderFade = smoothstep(0.0, 0.04, screenUV) * smoothstep(0.0, 0.04, 1.0 - screenUV);
    float2 refractOffset = (n.xz * (0.042 * LakePlane.y))
                         * saturate(verticalDepth * 0.45)
                         / (1.0 + distanceToEye * 0.014)
                         * (borderFade.x * borderFade.y);
    float2 refractUV = clamp(screenUV + refractOffset, LakeScreen.xy * 0.5, 1.0 - LakeScreen.xy * 0.5);
    float refractRawZ = SceneDepth.SampleLevel(PointClamp, refractUV, 0);
    float3 refractedBedWorld = bedWorld;
    float refractedVerticalDepth = verticalDepth;
    float refractedRayDepth = rayDepth;
    if (abs(refractRawZ - clearZ) > 1e-6)
    {
        float3 candBed = ReconstructWorld(refractUV, refractRawZ);
        if (candBed.y < input.world.y - 0.02)
        {
            refractedBedWorld = candBed;
            refractedVerticalDepth = max(0.0, input.world.y - candBed.y);
            refractedRayDepth = max(0.0, length(candBed - input.world));
        }
        else
        {
            refractUV = screenUV;
        }
    }
    else
    {
        refractUV = screenUV;
    }

    float3 unrefractedScene = SceneColor.SampleLevel(LinearClamp, screenUV, 0).rgb;
    float3 bedRadiance = SceneColor.SampleLevel(LinearClamp, refractUV, 0).rgb;

    // Spectral Beer-Lambert transmittance and finite-depth volumetric water column scattering.
    float3 viewRay = refract(-v, n, 1.0 / 1.333);
    float3 sunRay = refract(-Sun.xyz, float3(0, 1, 0), 1.0 / 1.333);
    float viewDepth = max(0.18, -viewRay.y);
    float sunDepth = max(0.25, -sunRay.y);
    float3 extinction = float3(0.42, 0.135, 0.085) * Eye.w;
    float3 scatter = float3(0.0024, 0.0115, 0.0110) * LakeOptics.rgb;

    // Animated sunlight caustics on shallow submerged terrain.
    if (LakePlane.z > 0.001 && hasBed && refractedVerticalDepth < 14.0)
    {
        float2 causticPos = refractedBedWorld.xz - sunRay.xz * (refractedVerticalDepth / sunDepth);
        float causticPattern = LakeCaustics(causticPos, Simulation.x);
        float causticFade = smoothstep(0.04, 0.45, refractedVerticalDepth)
                          * exp(-refractedVerticalDepth * 0.24 * Eye.w)
                          * (1.0 - smoothstep(45.0, 240.0, distanceToEye));
        bedRadiance *= 1.0 + causticPattern * causticFade * LakePlane.z * saturate(Sun.y * 3.0) * cloudVisibility * 0.85;
    }

    float3 bedTransmittance = exp(-extinction * refractedRayDepth);
    float3 loss = extinction * (1.0 + viewDepth / sunDepth);
    float3 column = scatter * (1.0 - exp(-loss * min(refractedRayDepth, 60.0))) / loss;
    float cosine = dot(viewRay, sunRay);
    float3 waterInScatter = column * (skyAmbient + sunlight * 0.82 * (0.42 + Sun.y + 0.18 * cosine * cosine));

    // Gentle subsurface turquoise glow through backlit wave crests in deeper water.
    float crest = smoothstep(0.02, 0.42, swell.w + 0.45 * chop.w) * smoothstep(0.35, 2.5, refractedVerticalDepth);
    float forward = pow(saturate(dot(viewRay.xz, Sun.xz) * 1.5), 3.0);
    float3 sss = sunlight * float3(0.04, 0.48, 0.58) * exp(-extinction * 1.6) * crest * (0.22 + 0.78 * forward) * Waves.w * 0.45;
    float3 water = bedRadiance * bedTransmittance + waterInScatter + sss;

    // Sky + volumetric cloud + screen-space mountain reflections.
    float3 r = reflect(-v, n);
    float3 sky = SkyRadiance(r, true, Sun, Eye.y) * Optics.w;
    if (Simulation.z > 0.0 && r.y > 0.0)
    {
        float2 uv = 0.5 + 0.5 * r.xz / (1.0 + r.y);
        float4 cloud = CloudReflection.SampleLevel(LinearClamp, uv, 0);
        sky = sky * cloud.a + cloud.rgb;
    }
    float3 reflection = lerp(water * 0.65, sky, smoothstep(-0.035, 0.15, r.y));
    float4 ssr = TraceMountainSSR(input.world, r, input.position.xy, clearZ, alpha);
    reflection = lerp(reflection, ssr.rgb, ssr.a);

    float fresnel = WaterFresnel(dot(n, v)) * (1.0 - alpha * 1.35);
    // Reduce Fresnel right at sub-centimeter waterline edges for seamless shore blending.
    fresnel *= smoothstep(0.0, 0.18, verticalDepth);
    float glint = SunGlitter(n, v, alpha) * smoothstep(0.0, 0.12, verticalDepth);
    float3 radiance = lerp(water, reflection, fresnel) + sunlight * min(glint * 0.145, 16.0);

    // Foam shading with relief micro-normals, AO, dynamic sky ambient, and wet sheen.
    float foamRimAO = 1.0 - 0.20 * smoothstep(0.03, 0.45, foam) * (1.0 - 0.40 * aged);
    radiance *= foamRimAO;

    float3 foamShadeNormal = normalize(lerp(bulkNormal, foamNormal, 0.65));
    float nlFoam = dot(foamShadeNormal, Sun.xyz);
    float wrap = saturate((nlFoam + 0.36) / 1.36);
    float foamDetailFade = 1.0 - smoothstep(0.16, 0.64, footprint * Grid.w);
    float foamReliefRatio = saturate(foamHeight / max(foam * (1.0 - 0.58 * aged), 1e-3));
    float foamAO = lerp(1.0, lerp(0.76, 1.0, saturate(0.25 + 0.75 * foamReliefRatio)), foamDetailFade);
    float hemi = 0.68 + 0.32 * saturate(foamShadeNormal.y);
    float3 foamAmbient = skyAmbient * (0.86 * hemi * foamAO);
    float3 foamColor = foamAmbient + sunlight * (0.12 + 0.78 * wrap) * lerp(0.84, 1.0, foamAO);
    foamColor *= lerp(1.0, float3(0.72, 0.82, 0.86), aged);
    float foamRoughness = lerp(0.24, 0.42, aged);
    float foamGlint = SunGlitter(foamShadeNormal, v, foamRoughness);
    float wetFresnel = WaterFresnel(dot(foamShadeNormal, v)) * (1.0 - 0.50 * aged);
    foamColor += reflection * (wetFresnel * 0.16) + sunlight * min(foamGlint * 0.055, 2.5);

    radiance = lerp(radiance, foamColor, foam);

    // Gentle distant atmospheric haze faded near shorelines so lake edges match terrain.
    float haze = (1.0 - exp2(-distanceToEye * 0.00012 * Optics.z)) * smoothstep(0.0, 4.0, verticalDepth);
    radiance = lerp(radiance, HorizonRadiance(dot(-v, Sun.xyz), Sun) * Optics.w, haze);

    // Smooth anti-aliased transition at the exact water-terrain intersection.
    float edgeAlpha = smoothstep(0.0, 0.07, verticalDepth);
    return float4(lerp(unrefractedScene, radiance, edgeAlpha), 1.0);
}
