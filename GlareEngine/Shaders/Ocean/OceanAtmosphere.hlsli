#ifndef OCEAN_ATMOSPHERE_HLSLI
#define OCEAN_ATMOSPHERE_HLSLI

#include "OceanCommon.hlsli"
#include "../VolumetricClouds/CloudAtmosphere.hlsli"

// Broaden only the direct highlight with the angular size of the active light.
// The surface roughness used for reflections stays continuous at twilight.
float WaterLightVariance()
{
    float radius = Solar.y >= 0.0 ? Discs.x : Discs.y;
    return radius * radius;
}

// Hash the four corners together. No wrapping noise tile is needed for foam.
float OceanNoise(float2 p)
{
    uint2 cell = asuint(int2(floor(p)));
    uint4 h = (cell.x + uint4(0, 1, 0, 1)) * 0x8da6b343u
            ^ (cell.y + uint4(0, 0, 1, 1)) * 0xd8163841u;
    h = (h ^ (h >> 16)) * 0x7feb352du;
    h = (h ^ (h >> 15)) * 0x846ca68bu;
    float4 corners = float4(h >> 8) * (1.0 / 16777216.0);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float2 rows = lerp(corners.xz, corners.yw, f.x);
    return lerp(rows.x, rows.y, f.y);
}

#endif
