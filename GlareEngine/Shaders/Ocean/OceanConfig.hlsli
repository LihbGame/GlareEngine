#ifndef OCEAN_CONFIG_HLSLI
#define OCEAN_CONFIG_HLSLI

// Shared by the C++ dispatch code and the HLSL FFT.
static const unsigned int OceanFFTLog2 = 9;
static const unsigned int OceanResolution = 1u << OceanFFTLog2;

#endif
