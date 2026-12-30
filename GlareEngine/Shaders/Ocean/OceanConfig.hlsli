#ifndef OCEAN_CONFIG_HLSLI
#define OCEAN_CONFIG_HLSLI

// Shared by the C++ dispatch code and the HLSL FFT.
static const unsigned int OceanFFTLog2 = 9;
static const unsigned int OceanResolution = 1u << OceanFFTLog2;

// The local foam field is independent of the periodic FFT patches.
// 6.25 cm/texel over 128 m preserves crisp near-surface breaking boundaries.
static const unsigned int OceanTrailResolution = 2048;
static const float OceanTrailSpacing = 0.0625f;

// Seamless GPU-baked multi-scale sea-foam atlas and tangent normal map.
static const unsigned int OceanFoamAtlasResolution = 1024;
static const unsigned int OceanFoamSeedResolution = OceanFoamAtlasResolution >> 3;

// Prefiltered stereographic sky + cloud reflection hemisphere and L2 SH buffer.
static const unsigned int OceanSkyEnvResolution = 256;
static const unsigned int OceanSkyEnvSeedResolution = 32;

#endif
