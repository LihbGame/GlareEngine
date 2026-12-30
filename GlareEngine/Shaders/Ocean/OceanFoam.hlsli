#ifndef OCEAN_FOAM_HLSLI
#define OCEAN_FOAM_HLSLI

// Soft Voronoi walls surround the hollow pockets of a draining foam sheet.
float FoamWalls(float2 p, float pixelWidth)
{
    int2 cell = int2(floor(p));
    float2 local = frac(p);
    float first = 8.0, second = 8.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            int2 offset = int2(x, y);
            uint2 index = asuint(cell + offset);
            uint h = (index.x * 0x8da6b343u) ^ (index.y * 0xd8163841u);
            h = (h ^ (h >> 16)) * 0x7feb352du;
            h = (h ^ (h >> 15)) * 0x846ca68bu;
            float2 jitter = float2(h & 65535u, h >> 16) * (0.8 / 65536.0);
            float2 delta = float2(offset) + 0.1 + jitter - local;
            float d = dot(delta, delta);
            second = min(second, max(first, d));
            first = min(first, d);
        }
    }
    float gap = sqrt(second) - sqrt(first);
    float aa = max(0.045, pixelWidth);
    return 1.0 - smoothstep(0.12 - aa, 0.12 + aa, gap);
}

// Returns float2(coverage, reliefHeight). reliefHeight fades continuously to 0
// at detail and opacity boundaries so screen-space derivatives remain artifact-free.
float2 Whitecaps(float2 p, float footprint, float mass, float aged)
{
    float opacity = 1.0 - exp2(-2.14 * Optics.x * mass);
    float width = footprint * Grid.w;
    float detail = 1.0 - smoothstep(0.16, 0.64, width);
    [branch]
    if (detail <= 0.0 || opacity <= 0.0)
        return float2(opacity, 0.0);

    // Carry the fine pattern with the same mean drift as the foam history.
    p -= FoamDrift() * Simulation.x;
    float2 q = float2(dot(p, Wind.xy), dot(p, float2(-Wind.y, Wind.x))) * Grid.w;
    float bend = OceanNoise(q * 0.94) - 0.5;
    q += float2(-0.19, 0.32) * bend;
    float streaks = OceanNoise(q * float2(0.89, 3.28)) - 0.5;
    float2 eddy = float2(0.84 * q.x - 0.54 * q.y, 0.54 * q.x + 0.84 * q.y);
    float lace = OceanNoise(eddy * float2(3.7, 6.4) + streaks) - 0.5;
    float grain = OceanNoise(q * 17.5 + lace) - 0.5;
    float thread = OceanNoise(eddy * float2(8.5, 26.0) + float2(lace, streaks) * 2.7) - 0.5;
    float ridges = 0.18 - abs(lace);
    // Let broad patches outlast the narrower streaks at grazing angles.
    float shape = 0.32 * bend + 0.72 * streaks * (1.0 - smoothstep(0.16, 0.36, width));
    float laceDetail = 1.0 - smoothstep(0.046, 0.15, width);
    shape += (0.55 * ridges + 0.38 * lace) * laceDetail;
    float fineDetail = 1.0 - smoothstep(0.012, 0.055, width);
    shape += (0.46 * grain + 0.52 * thread) * fineDetail;

    // Windrows drain into ribbons while active breakers retain dense white cores.
    float sheet = smoothstep(0.11, 0.90, opacity + shape) * saturate(0.37 + 1.3 * opacity);
    // Fade the sheet itself at thin edges. Blending back to raw opacity here
    // would brighten the perimeter of holes where the sheet has drained away.
    sheet *= smoothstep(0.0, 0.12, opacity);
    // Open gaps along the ribbons as they drain, even after individual bubbles
    // are too small to resolve. Keep the denser ridges visible between gaps.
    float gaps = smoothstep(-0.18, 0.22, -lace - 0.28 * streaks);
    sheet *= 1.0 - 0.72 * aged * gaps * laceDetail;
    float pores = smoothstep(0.16, 0.48, -lace - 0.54 * grain - 0.40 * streaks + 0.19 * aged);
    sheet *= 1.0 - 0.79 * pores * (1.0 - smoothstep(0.016, 0.06, width));

    // Fresh breaking foam piles into frothy pillows; drained aged film flattens out.
    float thickness = saturate(0.35 + 0.65 * opacity) * (1.0 - 0.58 * aged);
    float microRelief = 0.22 * ridges * laceDetail + 0.12 * grain * fineDetail;
    float relief = saturate(sheet * (0.78 + microRelief)) * thickness;

    float resolved = (1.0 - smoothstep(0.004, 0.021, width)) * smoothstep(0.01, 0.12, sheet);
    [branch]
    if (resolved > 0.0)
    {
        // Vary cell sizes and interrupt their edges as the film drains.
        float fleck = OceanNoise(eddy * 39.0 + 1.6 * grain) - 0.5;
        float2 curl = float2(0.54 * grain + 1.8 * lace, 0.35 * fleck - 0.72 * grain);
        float walls = FoamWalls(eddy * float2(22.0, 27.0) + curl, width * 29.0);
        float filled = saturate(0.46 + 0.37 * opacity + 0.50 * fleck + 0.19 * grain - 0.20 * aged);
        float bubbles = lerp(sheet * filled, sheet, walls * saturate(0.48 + grain + fleck));
        sheet = lerp(sheet, bubbles, resolved);
        relief = lerp(relief, relief * (0.82 + 0.32 * walls), resolved);
    }
    return float2(lerp(opacity, sheet, detail), relief * detail);
}

struct OceanFoamSample
{
    float coverage;
    float wetVeil;
    float thickness;
    float3 normalW;
    float cavityAO;
    float bubbleCrown;
};

float2 Rotate2D(float2 v, float c, float s)
{
    return float2(c * v.x - s * v.y, s * v.x + c * v.y);
}

float2 InvRotate2D(float2 v, float c, float s)
{
    return float2(c * v.x + s * v.y, -s * v.x + c * v.y);
}

float3 HashTriangleVertex(int2 v, uint seed)
{
    uint2 u = asuint(v);
    uint h0 = (u.x * 0x8da6b343u) ^ (u.y * 0xd8163841u) ^ (seed * 0x9e3779b9u);
    h0 = (h0 ^ (h0 >> 16)) * 0x7feb352du;
    h0 = (h0 ^ (h0 >> 15)) * 0x846ca68bu;
    uint h1 = (h0 ^ 0x91e10da5u) * 0x27d4eb2du;
    h1 ^= h1 >> 15;
    uint h2 = (h1 ^ 0x517cc1b7u) * 0x165667b1u;
    h2 ^= h2 >> 16;
    return float3(h0 >> 8, h1 >> 8, h2 >> 8) * (1.0 / 16777216.0);
}

// Compute enclosing equilateral triangle grid vertices & crisp barycentric weights
// (Deliot & Heitz 2019 Procedural Stochastic Textures by Tiling and Blending).
void TriangleGrid(float2 uv, out int2 v0, out int2 v1, out int2 v2, out float3 weights)
{
    // Skew UV into equilateral triangle lattice.
    float2 skewed = float2(uv.x - 0.57735027 * uv.y, 1.15470054 * uv.y);
    int2 base = int2(floor(skewed));
    float2 f = frac(skewed);
    float z = 1.0 - f.x - f.y;

    if (z > 0.0)
    {
        v0 = base;
        v1 = base + int2(1, 0);
        v2 = base + int2(0, 1);
        weights = float3(z, f.x, f.y);
    }
    else
    {
        v0 = base + int2(1, 1);
        v1 = base + int2(1, 0);
        v2 = base + int2(0, 1);
        weights = float3(-z, 1.0 - f.y, 1.0 - f.x);
    }
    // Sharpen weights slightly to preserve local micro-contrast without seam lines.
    weights = weights * weights;
    weights /= max(weights.x + weights.y + weights.z, 1e-5);
}

// Stochastic anti-tiled sampling of FoamAtlas + FoamNormalMap with per-vertex random rotation & offset.
// Eliminates all visible periodic tiling while preserving exact analytic gradients & normal orientation.
void SampleFoamStochastic(
    Texture2D<float4> foamAtlas,
    Texture2D<float4> foamNormalTex,
    SamplerState foamSampler,
    float2 uv,
    float2 ddxUV,
    float2 ddyUV,
    float latticeScale,
    uint seed,
    out float4 outAtlas,
    out float4 outNormal)
{
    int2 v0, v1, v2;
    float3 w;
    TriangleGrid(uv * latticeScale, v0, v1, v2, w);

    float3 r0 = HashTriangleVertex(v0, seed);
    float3 r1 = HashTriangleVertex(v1, seed);
    float3 r2 = HashTriangleVertex(v2, seed);

    float s0, c0, s1, c1, s2, c2;
    sincos(r0.z * 6.2831853, s0, c0);
    sincos(r1.z * 6.2831853, s1, c1);
    sincos(r2.z * 6.2831853, s2, c2);

    float2 uv0 = Rotate2D(uv, c0, s0) + r0.xy;
    float2 uv1 = Rotate2D(uv, c1, s1) + r1.xy;
    float2 uv2 = Rotate2D(uv, c2, s2) + r2.xy;

    float2 dx0 = Rotate2D(ddxUV, c0, s0), dy0 = Rotate2D(ddyUV, c0, s0);
    float2 dx1 = Rotate2D(ddxUV, c1, s1), dy1 = Rotate2D(ddyUV, c1, s1);
    float2 dx2 = Rotate2D(ddxUV, c2, s2), dy2 = Rotate2D(ddyUV, c2, s2);

    float4 a0 = foamAtlas.SampleGrad(foamSampler, uv0, dx0, dy0);
    float4 a1 = foamAtlas.SampleGrad(foamSampler, uv1, dx1, dy1);
    float4 a2 = foamAtlas.SampleGrad(foamSampler, uv2, dx2, dy2);
    outAtlas = a0 * w.x + a1 * w.y + a2 * w.z;

    float4 n0 = foamNormalTex.SampleGrad(foamSampler, uv0, dx0, dy0);
    float4 n1 = foamNormalTex.SampleGrad(foamSampler, uv1, dx1, dy1);
    float4 n2 = foamNormalTex.SampleGrad(foamSampler, uv2, dx2, dy2);
    float2 nXY = InvRotate2D(n0.xy, c0, s0) * w.x
               + InvRotate2D(n1.xy, c1, s1) * w.y
               + InvRotate2D(n2.xy, c2, s2) * w.z;
    float2 nZW = n0.zw * w.x + n1.zw * w.y + n2.zw * w.z;
    outNormal = float4(nXY, nZW);
}

// Multi-scale anti-tiled sea-foam synthesis:
//   - Infinite non-periodic world-space curl/wind-streak shaping (zero macro tiling)
//   - Stochastic triangle-grid 1024x1024 atlas sampling (zero micro/medium tiling)
//   - Concentrated solid frothy pillows on active breaking crests (`crestCore`)
//   - Creamy streaky wakes with sparse elongated tears (no Swiss-cheese grid)
OceanFoamSample EvaluateAtlasWhitecaps(
    Texture2D<float4> foamAtlas,
    Texture2D<float4> foamNormalTex,
    SamplerState foamSampler,
    float2 p,
    float2 dpdxP,
    float2 dpdyP,
    float3 v,
    float3 waveNormal,
    float2 macroSlope,
    float footprint,
    float mass,
    float crestCore,
    float aged)
{
    OceanFoamSample result;
    result.coverage = 0.0;
    result.wetVeil = 0.0;
    result.thickness = 0.0;
    result.normalW = waveNormal;
    result.cavityAO = 1.0;
    result.bubbleCrown = 0.0;

    float rawOpacity = 1.0 - exp2(-2.35 * Optics.x * mass);
    if (rawOpacity <= 0.001)
        return result;

    float width = footprint * Grid.w;
    float detailFade = 1.0 - smoothstep(0.35, 1.45, width);
    [branch]
    if (detailFade <= 0.001)
    {
        float denseBoost = saturate(rawOpacity + 0.35 * crestCore);
        result.coverage = denseBoost * lerp(0.88, 0.50, aged);
        result.thickness = saturate(result.coverage * lerp(0.55, 1.0, crestCore) * (1.0 - 0.50 * aged));
        return result;
    }

    // Wind-aligned surface tangent frame.
    float2 wDir = Wind.xy;
    float2 cDir = float2(-wDir.y, wDir.x);
    float3 Tw = float3(wDir.x, 0.0, wDir.y);
    Tw = normalize(Tw - waveNormal * dot(Tw, waveNormal));
    float3 Bw = cross(waveNormal, Tw);

    float2 dqx = float2(dot(dpdxP, wDir), dot(dpdxP, cDir)) * Grid.w;
    float2 dqy = float2(dot(dpdyP, wDir), dot(dpdyP, cDir)) * Grid.w;

    // World-space advected coordinates with non-periodic organic turbulent domain warp.
    float2 pDrift = p - FoamDrift() * Simulation.x;
    float2 q = float2(dot(pDrift, wDir), dot(pDrift, cDir)) * Grid.w;

    // Infinite non-periodic world-space wind streaks & swirling eddies (zero macro repetition).
    float2 macroWarp = float2(
        OceanNoise(q * float2(0.18, 0.32)) - 0.5,
        OceanNoise(q * float2(0.21, 0.35) + float2(17.3, -11.9)) - 0.5);
    float2 qWarped = q + macroWarp * float2(1.45, 0.95);
    float windStreakA = OceanNoise(qWarped * float2(0.34, 1.38));
    float windStreakB = OceanNoise(qWarped * float2(0.78, 2.75) + float2(5.1, -8.3));
    float eddySwirl = OceanNoise(qWarped * 1.15 + float2(windStreakA, -windStreakB) * 1.6);
    float worldStreaks = saturate(windStreakA * 0.52 + windStreakB * 0.30 + eddySwirl * 0.24);

    // Dual-phase gentle shear flow along wave slopes.
    float2 slopeLocal = float2(dot(macroSlope, wDir), dot(macroSlope, cDir));
    float2 shearFlow = float2(-slopeLocal.y, slopeLocal.x) * 0.18 + slopeLocal * 0.12;
    float phase0 = frac(Simulation.x / 6.0);
    float phase1 = frac(phase0 + 0.5);
    float flowBlend = abs(2.0 * phase0 - 1.0);
    float2 flowOff = lerp(shearFlow * (phase0 - 0.5), shearFlow * (phase1 - 0.5), flowBlend);

    // Subtle 3D relief parallax lifts thick breaking wave-crest whitecaps off the water surface.
    float parallaxFade = (1.0 - smoothstep(0.014, 0.085, width)) * smoothstep(0.10, 0.32, dot(waveNormal, v));
    float2 parallaxQ = 0.0;
    if (parallaxFade > 0.001 && (rawOpacity > 0.15 || crestCore > 0.15))
    {
        float2 viewTan = float2(dot(v, Tw), dot(v, Bw)) / max(dot(waveNormal, v), 0.28);
        float maxShift = (0.022 * saturate(rawOpacity) + 0.016 * crestCore) * (1.0 - 0.55 * aged) * parallaxFade;
        float hEst = saturate(worldStreaks * 0.55 + crestCore * 0.45);
        parallaxQ = -viewTan * (hEst * maxShift);
    }

    float2 qSample = q + parallaxQ + flowOff + macroWarp * 0.42;

    // Scale 1 (~1.65 m): stochastic anti-tiled organic froth billows + sparse elongated tears.
    float2 stretchMed = float2(0.48, 0.78);
    float4 medAtlas, medNorm;
    SampleFoamStochastic(
        foamAtlas, foamNormalTex, foamSampler,
        qSample * stretchMed, dqx * stretchMed, dqy * stretchMed,
        0.72, 13u, medAtlas, medNorm);

    // Scale 2 (~0.34 m, ~0.33 mm/texel): stochastic anti-tiled packed 3D micro-bubbles close up.
    float fineRes = 1.0 - smoothstep(0.028, 0.20, width);
    float4 fineAtlas = medAtlas;
    float4 fineNorm = medNorm;
    [branch]
    if (fineRes > 0.001)
    {
        float fineScale = 2.95;
        SampleFoamStochastic(
            foamAtlas, foamNormalTex, foamSampler,
            qSample * fineScale + float2(3.1, 7.7), dqx * fineScale, dqy * fineScale,
            0.85, 59u, fineAtlas, fineNorm);
    }

    // Separate the two physical foam regimes cleanly:
    //   1. Active Breaking Crest Core (`crestCore`): dense, concentrated, billowing frothy whitewater
    //      that fills holes completely into thick crashing whitecaps.
    //   2. Trailing Wake Tail (`aged` / residual): fluid wind-streaked creamy froth ribbons with
    //      only sparse organic elongated tears (NO uniform Swiss-cheese grid!).
    float frothBody = saturate(medAtlas.r * 0.62 + fineAtlas.r * 0.24 + worldStreaks * 0.34);
    float microBubbles = saturate(medAtlas.g * 0.42 + fineAtlas.g * 0.68);
    float sparseLace = lerp(medAtlas.b, medAtlas.b * 0.72 + fineAtlas.b * 0.28, fineRes);

    // As foam ages in the tail, blend mildly from creamy froth toward sparse elongated tears
    // while weighting strongly by non-periodic wind streaks so wakes feather into natural ribbons.
    float tailPattern = lerp(frothBody * 0.68 + sparseLace * 0.32,
                             sparseLace * 0.62 + worldStreaks * 0.38,
                             saturate(aged * 0.85));
    tailPattern = saturate(tailPattern + (worldStreaks - 0.48) * 0.42 + microBubbles * 0.08 - aged * 0.14);

    // Breaking crest core uses solid billowing froth (no tear cutouts!) so crests stay heavily concentrated.
    float crestPattern = saturate(frothBody * 0.58 + worldStreaks * 0.30 + microBubbles * 0.20 + 0.18 * crestCore);
    float pattern = lerp(tailPattern, crestPattern, saturate(crestCore * 1.15));

    // Dynamic threshold driven by combined mass + concentrated crest drive.
    float effectiveOpacity = saturate(rawOpacity + 0.42 * crestCore * (1.0 - rawOpacity));
    float edgeWidth = lerp(0.085, 0.24, smoothstep(0.008, 0.45, width));
    float cutoff = lerp(0.84, 0.04, pow(effectiveOpacity, 0.82));
    // Active breaking crests stay packed and dense; aged tails taper smoothly.
    cutoff -= 0.16 * crestCore;

    float mainMask = smoothstep(cutoff - edgeWidth, cutoff + edgeWidth, pattern)
                   * smoothstep(0.0, 0.05, effectiveOpacity);

    // Dense unbroken froth core right on the active plunging crest lip.
    float denseCoreMask = smoothstep(0.28, 0.76, crestCore * (0.72 + 0.55 * frothBody))
                        * smoothstep(0.04, 0.18, Optics.x);
    float detailedCov = saturate(max(mainMask, denseCoreMask));

    // Soft translucent wet aerated foam collar smoothly marries crisp foam into glossy ocean water.
    float veilEdge = lerp(0.18, 0.30, smoothstep(0.01, 0.35, width));
    float veilMask = smoothstep(cutoff - veilEdge - 0.06, cutoff + 0.08, pattern + 0.06 * microBubbles)
                   * smoothstep(0.0, 0.07, effectiveOpacity);
    result.wetVeil = saturate(veilMask * (1.0 - detailedCov * 0.82) * lerp(0.44, 0.24, aged)) * detailFade;

    float farCov = effectiveOpacity * lerp(0.88, 0.50, aged);
    result.coverage = lerp(farCov, detailedCov, detailFade);

    // Physical foam thickness: thick opaque 3D pillows on crests, thinner wet ribbons in tails.
    float relief = saturate(medAtlas.a * 0.56 + fineAtlas.a * 0.34 + worldStreaks * 0.18);
    float excess = saturate((pattern - cutoff) * 1.85 + 0.35 * effectiveOpacity);
    result.thickness = saturate(result.coverage * (0.30 + 0.70 * excess) * (0.50 + 0.50 * relief)
                                * lerp(1.0 - 0.55 * aged, 1.0, saturate(crestCore * 1.2)));

    // Analytic tangent-space bubble + billow normals (already inverse-rotated per stochastic triangle).
    float2 nCombQ = medNorm.xy * 0.58 + fineNorm.xy * (0.62 * fineRes + 0.14);
    float normalWeight = detailFade * smoothstep(0.04, 0.24, dot(waveNormal, v))
                       * saturate(0.48 + 0.82 * result.thickness);
    float2 nScaled = nCombQ * (0.86 * normalWeight);
    float nLen = length(nScaled);
    nScaled *= min(1.0, 0.78 / max(nLen, 1e-5));
    float nz = sqrt(max(0.14, 1.0 - dot(nScaled, nScaled)));
    result.normalW = normalize(Tw * nScaled.x + Bw * nScaled.y + waveNormal * nz);

    float rawAO = lerp(medNorm.z, medNorm.z * 0.54 + fineNorm.z * 0.46, fineRes);
    result.cavityAO = lerp(1.0, saturate(rawAO * lerp(0.82, 1.08, relief)), detailFade);
    result.bubbleCrown = saturate((fineNorm.w * 0.68 + medNorm.w * 0.32) * fineRes * (0.45 + 0.55 * microBubbles));
    return result;
}

#endif
