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

#endif
