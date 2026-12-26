#ifndef OCEAN_FFT_HLSLI
#define OCEAN_FFT_HLSLI

#include "OceanCommon.hlsli"

static const uint FFTSize = OceanResolution;
static const float TauFFT = 6.28318530718;

// Two independent complex transforms per lane. Each stage reads the previous
// bank only, so one group barrier per stage suffices even across hardware waves.
groupshared float4 FFTBank[2][FFTSize];

float4 InverseFFT(uint lane, float4 value)
{
    FFTBank[0][reversebits(lane) >> (32 - OceanFFTLog2)] = value;
    [unroll]
    for (uint stage = 0; stage < OceanFFTLog2; ++stage)
    {
        GroupMemoryBarrierWithGroupSync();
        uint stride = 1u << stage;
        uint even = lane & ~stride;
        float4 a = FFTBank[stage & 1][even];
        float4 b = FFTBank[stage & 1][even + stride];

        float sine, cosine;
        sincos(TauFFT * (lane & (2 * stride - 1)) / (2 * stride), sine, cosine);
        value = a + cosine * b + sine * float4(-b.y, b.x, -b.w, b.z);
        if (stage + 1 < OceanFFTLog2)
            FFTBank[(stage + 1) & 1][lane] = value;
    }
    // Spectrum samples are Fourier series coefficients, already scaled by dk.
    return value;
}

#endif
