#ifndef OCEAN_CONFIG_HLSLI
#define OCEAN_CONFIG_HLSLI

// Shared by the C++ dispatch code and the HLSL FFT.
static const unsigned int OceanFFTLog2 = 9;
static const unsigned int OceanResolution = 1u << OceanFFTLog2;

// The local foam field is independent of the periodic FFT patches.
static const unsigned int OceanTrailResolution = 1024;
static const float OceanTrailSpacing = 0.15625f;

#endif
