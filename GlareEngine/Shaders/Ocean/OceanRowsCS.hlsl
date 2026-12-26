#include "OceanFFT.hlsli"

RWTexture2D<float4> RowSpectrum : register(u0);

uint HashMode(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}

// Cross-fade variance between adjacent bands, tapering before Nyquist.
float HighPass(float k, float lengthMeters, bool shortest)
{
    float cycles = k * lengthMeters / TauFFT;
    return shortest ? smoothstep(96.0, 158.0, cycles) : smoothstep(48.0, 80.0, cycles);
}

float4 OceanMode(uint2 bin)
{
    uint cascade = (uint)Simulation.z;
    float dk = TauFFT / Lengths[cascade];
    int2 mode = int2((bin + FFTSize / 2) & (FFTSize - 1)) - int(FFTSize / 2);
    float k = length(float2(mode)) * dk;
    if (k == 0.0 || k >= (cascade == 2 ? 158.0 : 80.0) * dk)
        return 0.0;

    float band = 1.0 - HighPass(k, Lengths[cascade], cascade == 2);
    if (cascade > 0)
        band *= HighPass(k, Lengths[cascade - 1], false);

    // Pierson-Moskowitz S(omega) mapped to 2D wave numbers by
    // d(omega)/dk / k, with a normalized forward cosine-squared lobe.
    float2 direction = float2(mode) * (dk / k);
    float alignment = dot(direction, ToLocalXZ(Wind.xy, cascade));
    float wind19 = max(1.026 * Wind.z, 0.1);
    float ratio = 9.81 / (wind19 * wind19 * k);
    float k2 = k * k;
    float variance = 0.00405 * exp(-0.74 * ratio * ratio) / (k2 * k2);
    variance *= (4.0 / TauFFT) * alignment * alignment * band * dk * dk;

    // Only the downwind half-plane carries independent modes. The opposite
    // bin reuses its seed and conjugates the result to produce a real height.
    uint2 forwardBin = alignment < 0.0 ? ((FFTSize - bin) & (FFTSize - 1)) : bin;
    // Keep the phase of existing waves when adding the finest frequency band.
    uint2 wrapped = forwardBin & 255u;
    uint seed = wrapped.x + 256u * (wrapped.y + 256u * cascade);
    if (any(abs(mode) >= 128))
        seed = 0x100000u + forwardBin.x + FFTSize * forwardBin.y;
    float2 random = (float2(HashMode(seed), HashMode(seed ^ 0x91e10da5u)) + 0.5) / 4294967296.0;
    float radius = Wind.w * sqrt(-0.5 * variance * log(random.x));
    float phase = TauFFT * random.y - sqrt(9.81 * k) * Simulation.x;
    float2 height;
    sincos(phase, height.y, height.x);
    height *= radius;
    if (alignment < 0.0)
        height.y = -height.y;

    // X and Z are i*k_hat*height. Pack the spectra of X + i*Z and height.
    float2 horizontal = Waves.x * float2(-height.y, height.x);
    float2 xz = direction.x * horizontal + direction.y * float2(-horizontal.y, horizontal.x);
    return float4(xz, height);
}

[numthreads(FFTSize, 1, 1)]
void main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint2 bin = uint2(lane, group.x);
    RowSpectrum[bin] = InverseFFT(lane, OceanMode(bin));
}
