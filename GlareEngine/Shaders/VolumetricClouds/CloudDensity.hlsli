#ifndef VOLUMETRIC_CLOUD_DENSITY_HLSLI
#define VOLUMETRIC_CLOUD_DENSITY_HLSLI

Texture2DArray<float4> CloudVolume : register(t0);
Texture2D<float4> CloudWeather : register(t1);
SamplerState CloudWrap : register(s0);

static const float OriginalProfile = 3.0;
static const float CauliflowerProfile = 4.0;

// Hardware filters XY. Interpolate the two periodic array slices around Z.
float4 CloudNoise(float3 uvw)
{
    float z = frac(uvw.z) * 128.0 - 0.5;
    int layer = int(floor(z));
    float4 a = CloudVolume.SampleLevel(CloudWrap, float3(uvw.xy, layer & 127), 0);
    float4 b = CloudVolume.SampleLevel(CloudWrap, float3(uvw.xy, (layer + 1) & 127), 0);
    return lerp(a, b, frac(z));
}

float WorleyFBM(float3 cells)
{
    return dot(cells, float3(0.625, 0.25, 0.125));
}

// Rotate the cloud lobes relative to the main mass.
float3 DetailPosition(float3 q)
{
    // Orthonormal basis keeps the cell size independent of direction.
    return float3(dot(q, float3(0.36, -0.48, 0.80)),
                  dot(q, float3(0.80, 0.60, 0.00)),
                  dot(q, float3(-0.48, 0.64, 0.60)));
}

// Dilate the low end with inverted cellular noise. The upper endpoint stays
// fixed, so the interior remains solid when the edge pattern changes.
float CloudMass(float3 uvw)
{
    float4 noise = CloudNoise(uvw);
    // Original already includes the Worley term in R.
    if (CloudNoiseProfile == OriginalProfile)
        return noise.r;
    float cells = WorleyFBM(noise.gba);
    return (noise.r + cells) / (1.0 + cells);
}

// Low clouds share the condensation level. Updrafts form deep towers while
// the more stable parts of the weather field favour broken, shallow banks.
// X retains surface relief, Y adds full erosion for translucent margins.
float2 CloudDensity(float3 world, float height01, float3 detail, out float rain)
{
    rain = 0;
    if (height01 <= 0.0 || height01 >= 1.0)
        return 0;

    float3 p = world;
    p.xz -= Drift.xy + Drift.zw * (160.0 * height01);
    float4 weather = CloudWeather.SampleLevel(CloudWrap, p.xz / 96000.0, 0);
    // A second, oblique weather footprint resolves individual thermals
    // within each broad moist region. Both fields follow the same wind.
    float2 uv = float2(dot(p.xz, float2(0.8, 0.6)), dot(p.xz, float2(-0.6, 0.8)));
    bool cauliflower = CloudNoiseProfile == CauliflowerProfile;
    float4 local = CloudWeather.SampleLevel(CloudWrap, uv / (cauliflower ? 32000.0 : 18300.0) + 0.31, 0);
    float moisture = 0.31 * (weather.r - 0.5) + 0.36 * (local.r - 0.5)
                   + 0.92 * (CloudShape.x - 0.5);
    float buoyancy = 0.58 * local.g + 0.42 * weather.g + moisture * 0.42;
    float lift = smoothstep(0.51, 0.98, buoyancy);
    float bottom = 0.037 + (weather.a - 0.5) * 0.045 + (local.b - 0.5) * 0.034;
    float z = height01 - bottom;
    float towerDepth = 0.21 + 0.74 * lift * lift;
    float h = z / towerDepth;
    // Broaden the shoulders of strong updrafts. Local moisture still
    // controls coverage, but its fine peaks have less influence on height.
    float updraft = smoothstep(0.45, 1.02, buoyancy - 0.06 * (local.r - 0.5));
    float towerWeight = smoothstep(0.12, 0.66, lift);
    float capH = lerp(h, z / (0.21 + 0.74 * updraft * lerp(updraft, 1.0, 0.33)), towerWeight);
    float bankDepth = 0.16 + 0.14 * local.r;
    float bankH = (z - 0.016) / bankDepth;
    // A shallow condensation ramp and a convex cap leave headroom for
    // the shape field. Stronger columns keep a connected, narrower core.
    float2 ramp = float2(0.13 * towerDepth, 0.22 * bankDepth);
    float2 envelope = 1.0 - smoothstep(float2(0.32, 0.39), 1.0, float2(capH, bankH));
    float2 threshold = saturate(float2(0.537 - 0.065 * lift, 0.50 + 0.065 * lift)
                             - moisture + 0.36 * (1.0 - CloudAmounts.xy));
    if (cauliflower)
    {
        // Reserve the highest towers for strong updrafts, leaving a broad
        // shoulder for the 3D field to shape the crown.
        float depth = 0.31 + 0.65 * updraft * updraft;
        ramp.x = 0.10 * depth;
        envelope.x = 1.0 - smoothstep(0.30, 1.0, z / depth);
        threshold.x = saturate(0.41 - 0.085 * lift - 1.22 * moisture + 0.32 * (1.0 - CloudAmounts.x));
    }
    // Reject empty space before sampling the volume, allowing for the
    // maximum downward displacement of the condensation level.
    float amplitude = min(max(0.0, 0.85 * bottom), min(0.023, 62.0 / CloudShape.w));
    if (z <= -amplitude || !any(min(envelope - threshold, CloudAmounts.xy) > 0.0))
        return 0;

    // Reuse the advected billows for subtle folds under dense clouds.
    // Displace only the lower ramp, leaving the crown and weather intact.
    p.y -= Simulation.x * 0.10;
    float4 puff = CloudNoise(DetailPosition(p) / 2120.0 + 0.28);
    float folds = dot(puff.gba - 0.47, float3(2.4, 1.1, 0.5));
    float baseZ = z + amplitude * folds * rsqrt(1.0 + folds * folds);
    envelope *= smoothstep(0.0, ramp, float2(baseZ, baseZ - 0.016));

    // Narrow vertical cores carry a second population of round lobes.
    // Their centres are independent of the weather map's cell boundaries.
    float lobes = 0.46 * puff.r + 0.34 * puff.g + 0.15 * puff.b + 0.05 * puff.a + 0.12;
    float2 body = 0.0;
    if (CloudAmounts.x > 0.0 && envelope.x > threshold.x)
    {
        float3 q = float3(uv.x, p.y, uv.y);
        [branch]
        if (cauliflower)
        {
            float4 core = CloudNoise(q / float3(10700, 14300, 10700));
            float4 head = CloudNoise(DetailPosition(p.zxy) / 4650.0 + 0.61);
            float mass = saturate(0.54 * core.r + 0.30 * head.r + 0.16 * head.g + 0.125);
            // Erode after shaping and applying coverage so even a dense core
            // has relief where the height gradient cuts through its crown.
            float covered = (mass * envelope.x - threshold.x) / max(0.01, 1.0 - threshold.x);
            float erosion = 0.38 * (1.0 - head.g) + 0.29 * (1.0 - puff.g) + 0.13 * (1.0 - puff.b);
            body.x = (covered - erosion) / (1.0 - erosion);
        }
        else
        {
            float core = CloudMass(CloudNoiseProfile == OriginalProfile ? p / 12800.0 : q / float3(7100, 16400, 7100));
            float mass = lerp(core, lobes, 0.46);
            float crown = smoothstep(0.32, 0.54, capH) * towerWeight;
            [branch]
            if (crown > 0.0)
            {
                // Larger round cells carry the finer lobes on the upper surface.
                float4 head = CloudNoise(DetailPosition(p.zxy) / 4580.0 + 0.61);
                float cap = 0.74 * head.g + 0.26 * head.b;
                mass = lerp(mass, saturate(mass + 0.59 * (cap - 0.45) + 0.035), crown);
            }
            body.x = envelope.x * mass - threshold.x;
        }
    }
    if (CloudAmounts.y > 0.0 && envelope.y > threshold.y)
    {
        // Tilt the horizontal slice through the volume so crossing either
        // horizontal tile length does not return to the same noise column.
        float3 bankUV = DetailPosition(p / float3(4900, 2690, 3980)).zxy;
        float bank = CloudMass(bankUV + 0.37);
        if (cauliflower)
            body.y = saturate(bank + 0.85 * (lobes - 0.56) - 0.12) + envelope.y - 1.0 - threshold.y;
        else
            body.y = envelope.y * saturate(bank + 0.48 * (lobes - 0.56)) - threshold.y;
    }
    float base = max(body.x, body.y);
    if (base <= 0.0)
        return 0;

    rain = CloudControl.y * smoothstep(0.28, 0.76, weather.r) * saturate(0.35 + weather.b);

    // Only the broadest detail band follows the volume into the light probes.
    float meanCut = (cauliflower ? 0.115 : 0.072) * CloudControl.x;
    float2 cut = meanCut;
    float shell = 1.0 - smoothstep(0.15, 0.30, base);
    float florets = 0.0;
    if (cauliflower)
    {
        // Keep folds at the condensation level and taper them inside the core.
        florets = smoothstep(0.0, 0.10, body.x) * (1.0 - smoothstep(0.36, 0.75, base));
    }
    [branch]
    if (detail.x * max(shell, florets) > 0.0 && meanCut > 0.0)
    {
        // Advect the erosion bands faster along the wind with a slightly
        // stronger upward bias, reusing the single 128^3 volume without curl warp.
        float3 q = p;
        q.xz -= 0.22 * Drift.xy;
        q.y -= Simulation.x * 0.14;
        if (CloudDetailStrength.x > 0.0)
        {
            float4 cells = CloudNoise(DetailPosition(q.zxy) / (cauliflower ? 970.0 : 1960.0));
            float relief = WorleyFBM(cells.gba) - 0.47;
            if (cauliflower)
            {
                // Reuse the cluster field at 970 m and carve smaller folds
                // with the finer octaves already fetched for the surface.
                float buds = 0.54 * (cells.r - 0.54) + 0.36 * (cells.g - 0.47)
                           + 0.22 * (cells.b - 0.47) + 0.13 * (puff.a - 0.47);
                buds *= CloudDetailStrength.x;
                body.x += buds * rsqrt(1.0 + 16.0 * buds * buds)
                        * florets * detail.x * CloudControl.x;
                relief *= -1.95;
            }
            else
            {
                relief *= lerp(1.0, -1.0, smoothstep(0.02, 0.20, h));
                relief += 0.50 * (cells.a - 0.47) + 0.22 * (cells.b - 0.47);
            }
            cut += meanCut * clamp(2.05 * relief * CloudDetailStrength.x, -0.56, 0.56) * detail.x * shell;
        }

        float fringe = 1.0 - smoothstep(0.07 + 0.07 * detail.z, 0.16 + 0.12 * detail.z, base);
        [branch]
        if (detail.y * fringe > 0.0 && CloudDetailStrength.y > 0.0)
        {
            float4 fine = CloudNoise(DetailPosition(q.yzx) / 480.0 + 0.37);
            float micro = 0.54 * (fine.g - 0.47) + 0.28 * (fine.r - 0.5)
                        + 0.18 * (fine.b - 0.47) * detail.y;
            // Resolve small curls only on nearby surfaces. Rotate the fine field
            // independently and advect it with the same wind as the larger folds.
            [branch]
            if (detail.z > 0.0)
            {
                float4 curls = CloudNoise(DetailPosition(q) / 192.0 + 0.73);
                // Fade the shortest wavelengths first to reduce undersampling on long steps.
                float ripple = 0.48 * (curls.b - 0.47) + 0.32 * (fine.a - 0.47);
                micro += detail.z * (1.12 * (curls.g - 0.47) + 0.65 * (fine.g - 0.47) + detail.z * ripple);
            }
            float strength = CloudDetailStrength.y;
            float limit = (0.43 + 0.92 * detail.z) * max(1.0, 0.5 * strength);
            float change = clamp(2.25 * micro * strength, -limit, limit);
            // Preserve part of the local edge even when another cloud fills the ray behind it.
            cut = max(0.0, cut - meanCut * change * detail.y * fringe * float2(0.80 * detail.z, 1.0));
        }
    }
    float2 scale = rcp(1.0 - cut);
    // Roll off extinction smoothly so dense cells still retain gradients.
    float2 tower = max(0.0, (body.x - cut) * scale * 9.0);
    float2 bank = max(0.0, (body.y - cut) * scale * 6.0);
    if (cauliflower)
    {
        // Cluster erosion already steepens the density ramp. Roll off more
        // gradually and retain water content variations inside dense lobes.
        float variation = dot(puff.gba - 0.47, float3(1.5, 1.0, 0.55));
        float packing = 1.0 + variation * rsqrt(1.0 + 2.0 * variation * variation);
        tower *= rcp(1.0 + 0.75 * tower) * CloudAmounts.x * packing;
    }
    else
        tower *= rsqrt(1.0 + tower * tower) * CloudAmounts.x;
    bank *= rsqrt(1.0 + bank * bank) * CloudAmounts.y;
    return max(tower, bank * 0.68);
}

// Upper winds advect the layers at distinct speeds. Use the same ratios for
// reprojection so changing the wind bearing never rotates the entire texture.
static const float MidSpeed = 1.45;
static const float HighSpeed = 2.1;

float4 MidWeather(float2 p)
{
    return CloudWeather.SampleLevel(CloudWrap, p / 76000.0 + 0.421, 0);
}

float MidField(float coverage)
{
    return smoothstep(0.43, 0.94, coverage + (CloudShape.x - 0.5) * 1.45);
}

float Altocumulus(float2 xz, float h)
{
    float2 p = xz - MidSpeed * Drift.xy;
    float4 weather = MidWeather(p);
    float field = MidField(weather.r);
    if (field <= 0.0)
        return 0;

    // Organize small rounded tufts into gently bending rows.
    p.y += (weather.a - 0.5) * 290.0;
    float2 row = float2(dot(p, float2(0.8, 0.6)), dot(p, float2(-0.6, 0.8)));
    float4 cells = CloudNoise(float3(row / float2(7600, 4200), 0.31 + h * 0.086));
    float clumps = dot(cells, float4(0.28, 0.45, 0.19, 0.08));
    float profile = saturate(1.0 - 4.0 * (h - 0.5) * (h - 0.5));
    float3 q = DetailPosition(float3(row.x, h * 154.0, row.y));
    float detail = WorleyFBM(CloudNoise(q / 1960.0 + 0.6).gba);
    float body = clumps + 0.16 * field + 0.24 * (detail - 0.5) - 0.57 - 0.28 * (1.0 - profile);
    return field * profile * saturate(body * 5.0);
}

float2 CirrusFlow(float2 xz, float h)
{
    float2 p = xz - HighSpeed * Drift.xy - Drift.zw * (h * 560.0);
    return float2(dot(p, float2(0.62, -0.785)), dot(p, float2(0.785, 0.62)));
}

float4 HighWeather(float2 flow)
{
    return CloudWeather.SampleLevel(CloudWrap, flow / float2(138000, 70000) + 0.128, 0);
}

float HighField(float coverage)
{
    return smoothstep(0.30, 0.91, coverage + (CloudShape.x - 0.5) * 1.4);
}

float Cirrus(float2 xz, float h)
{
    float2 flow = CirrusFlow(xz, h);
    float4 weather = HighWeather(flow);
    float field = HighField(weather.r);
    if (field <= 0.0)
        return 0;

    // Deflect long filaments with a smooth potential before adding fine fibres.
    float4 bend = CloudWeather.SampleLevel(CloudWrap, flow / 89000.0 + 0.73, 0);
    float4 eddies = CloudWeather.SampleLevel(CloudWrap, flow / 22500.0 + 0.24, 0);
    flow.y += 4400.0 * (bend.g - 0.5) + 540.0 * (eddies.r - 0.5) + 80.0 * weather.a;
    flow.x += 2700.0 * (bend.r - 0.5);
    float veil = CloudWeather.SampleLevel(CloudWrap, flow / float2(72000, 17800), 0).r;
    float fibres = CloudWeather.SampleLevel(CloudWrap, flow / float2(38000, 3000) + 0.51, 0).r;
    float profile = saturate(1.0 - 4.0 * (h - 0.5) * (h - 0.5));
    return field * profile * smoothstep(0.27, 0.94, 0.50 * veil + 0.32 * fibres + 0.18 * eddies.g);
}

#endif
