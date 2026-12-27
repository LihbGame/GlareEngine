#include "GrassCommon.hlsli"

RWByteAddressBuffer gIndirectArgs                     : register(u0);
RWStructuredBuffer<GrassBladeInstance> gBladesLOD0    : register(u1);
RWStructuredBuffer<GrassBladeInstance> gBladesLOD1    : register(u2);
RWStructuredBuffer<GrassBladeInstance> gBladesLOD2    : register(u3);

bool IsGrassSphereOutsideFrustum(float3 center, float radius)
{
    [unroll]
    for (int i = 0; i < 6; ++i)
    {
        float4 plane = gGrassFrustumPlanes[i];
        float d = dot(plane.xyz, center) + plane.w;
        if (d < -radius)
        {
            return true;
        }
    }
    return false;
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    if (DTid.x >= gGridDim || DTid.y >= gGridDim)
    {
        return;
    }

    // World-snapped integer cell coordinates so blade hashes remain 100% stable as camera moves
    float2 cellOriginWorld = gGridOriginXZ + float2(DTid.xy) * gBladeSpacing;
    float2 worldCellId = floor(cellOriginWorld / max(gBladeSpacing, 0.01f) + 0.5f);

    // Stratified jitter within cell to eliminate grid regularity
    float2 jitter = GrassHash22(worldCellId + float2(17.1f, 53.7f));
    float2 worldXZ = cellOriginWorld + (jitter - 0.5f) * gBladeSpacing * 0.92f;

    // Fast horizontal circular distance check before any texture fetch
    float2 toCamXZ = worldXZ - gEyePosW.xz;
    float distXZSq = dot(toCamXZ, toCamXZ);
    if (distXZSq > gMaxRenderDist * gMaxRenderDist)
    {
        return;
    }

    // Sample committed ProceduralTerrain Clipmap (LOD0 -> LOD1 -> LOD2)
    GrassTerrainSample terrain = SampleTerrainClipmapForGrass(worldXZ);
    if (!terrain.Valid)
    {
        return;
    }

    // Habitat mask: grass weight, slope, and snow exclusion
    float grassWeight = terrain.MaterialWeights.r;
    float slope = 1.0f - saturate(terrain.NormalW.y);
    if (grassWeight < gMinGrassWeight || slope > gMaxSlope || terrain.SnowWeight > gMaxSnowWeight)
    {
        return;
    }

    // Smooth habitat density transition near grass patch borders
    float habitatStrength = smoothstep(gMinGrassWeight, min(gMinGrassWeight + 0.25f, 1.0f), grassWeight);
    habitatStrength *= 1.0f - smoothstep(gMaxSlope * 0.65f, gMaxSlope, slope);
    habitatStrength *= 1.0f - smoothstep(gMaxSnowWeight * 0.5f, gMaxSnowWeight, terrain.SnowWeight);

    float bladeHash = GrassHash12(worldCellId + float2(91.3f, 29.4f));
    if (bladeHash > saturate(habitatStrength * 1.15f))
    {
        return;
    }

    // Exact 3D distance & frustum culling (with wind/height bounding sphere)
    float dist = distance(terrain.PositionW, gEyePosW);
    if (dist > gMaxRenderDist)
    {
        return;
    }

    float maxBladeExtent = max(gBladeHeightMax * 1.65f, 1.5f);
    float3 cullCenter = terrain.PositionW + float3(0.0f, gBladeHeightMax * 0.5f, 0.0f);
    if (IsGrassSphereOutsideFrustum(cullCenter, maxBladeExtent))
    {
        return;
    }

    // Stable world-space stochastic density thinning with distance (zero temporal popping!)
    float thinT = saturate((dist - gDensityFalloffStart) / max(gMaxRenderDist - gDensityFalloffStart, 1.0f));
    float keepProbability = lerp(1.0f, 0.16f, thinT * thinT);
    float thinHash = GrassHash12(worldCellId * 1.37f + float2(131.7f, 67.3f));
    if (thinHash > keepProbability)
    {
        return;
    }

    // Smooth scale-down near maximum render distance for invisible horizon fade
    float fadeStart = gMaxRenderDist * 0.82f;
    float fadeScale = 1.0f - smoothstep(fadeStart, gMaxRenderDist, dist);
    if (fadeScale <= 0.02f)
    {
        return;
    }

    // Voronoi Clumping (Ghost of Tsushima GDC 2021)
    GrassClumpSample clump = EvaluateGrassVoronoiClump(worldXZ, gClumpScale);

    // Height: clump coherence + blade variation + habitat edge tapering (shorter grass at meadow edges)
    float clumpHeightT = lerp(bladeHash, clump.ClumpHash, gClumpHeightInfluence);
    float edgeTaper = lerp(0.45f, 1.0f, saturate(habitatStrength));
    float height = lerp(gBladeHeightMin, gBladeHeightMax, clumpHeightT) * edgeTaper;

    // Slight clump center fullness (center blades slightly taller, outer blades slightly more arched)
    height *= lerp(1.12f, 0.85f, clump.DistToCenter);

    // Width compensation as blades thin out with distance to preserve coverage & silhouette mass
    float widthBoost = lerp(1.0f, 1.0f + gWidthCompensation, thinT);
    float widthHash = GrassHash12(worldCellId + float2(47.2f, 83.9f));
    float width = lerp(gBladeWidthMin, gBladeWidthMax, widthHash) * widthBoost;

    // Facing direction: blend individual random facing with clump direction and gentle radial fan from clump center
    float indivAngle = GrassHash12(worldCellId + float2(11.7f, 211.3f)) * PI2;
    float2 indivDir = float2(cos(indivAngle), sin(indivAngle));
    float2 fromClumpCenter = worldXZ - clump.ClumpCenterXZ;
    float2 radialDir = (dot(fromClumpCenter, fromClumpCenter) > 1e-4f) ? normalize(fromClumpCenter) : clump.ClumpDir;
    float2 facingDir = normalize(lerp(indivDir, clump.ClumpDir, gClumpFacingInfluence) + radialDir * gClumpLeanPull);

    // Static bend: outer clump blades fan outward more gracefully
    float bendHash = GrassHash12(worldCellId + float2(61.9f, 173.1f));
    float bend = lerp(gBladeBendMin, gBladeBendMax, bendHash) * lerp(0.75f, 1.25f, clump.DistToCenter);

    // Macro meadow color & dryness variation (healthy lush patches vs warm golden-straw dry patches)
    float macroDry = GrassFBM2(worldXZ * 0.018f + float2(5.2f, 9.7f));
    float dryness = saturate((macroDry * 0.65f + clump.ClumpHash * 0.35f - 0.35f) * 1.8f) * gDryPatchAmount;
    dryness = saturate(dryness + slope * 0.35f);

    // Clump center ambient occlusion (dense clump core is slightly darker near ground)
    float clumpAO = lerp(0.68f, 1.0f, clump.DistToCenter);

    GrassBladeInstance inst;
    inst.PositionW = terrain.PositionW;
    inst.Height = height;
    inst.TerrainNormal = terrain.NormalW;
    inst.Width = width;
    inst.FacingDir = facingDir;
    inst.Bend = bend;
    inst.ClumpHash = clump.ClumpHash;
    inst.BladeHash = bladeHash;
    inst.AO = clumpAO;
    inst.Dryness = dryness;
    inst.FadeScale = fadeScale;

    // Bucket into LOD0 / LOD1 / LOD2 indirect instance buffers
    if (dist < gLOD0Dist)
    {
        uint outIdx;
        gIndirectArgs.InterlockedAdd(4, 1, outIdx);
        if (outIdx < gMaxInstancesLOD0)
        {
            gBladesLOD0[outIdx] = inst;
        }
        else
        {
            gIndirectArgs.InterlockedMin(4, gMaxInstancesLOD0);
        }
    }
    else if (dist < gLOD1Dist)
    {
        uint outIdx;
        gIndirectArgs.InterlockedAdd(24, 1, outIdx);
        if (outIdx < gMaxInstancesLOD1)
        {
            gBladesLOD1[outIdx] = inst;
        }
        else
        {
            gIndirectArgs.InterlockedMin(24, gMaxInstancesLOD1);
        }
    }
    else
    {
        uint outIdx;
        gIndirectArgs.InterlockedAdd(44, 1, outIdx);
        if (outIdx < gMaxInstancesLOD2)
        {
            gBladesLOD2[outIdx] = inst;
        }
        else
        {
            gIndirectArgs.InterlockedMin(44, gMaxInstancesLOD2);
        }
    }
}
