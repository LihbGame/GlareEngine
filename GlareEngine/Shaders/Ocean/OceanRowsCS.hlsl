#include "OceanFFT.hlsli"

RWTexture2D<float4> RowSpectrum : register(u0);

static const float Gravity = 9.81;
static const float SurfaceTensionOverRho = 7.4e-5; // Water surface tension / density (m^3/s^2)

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

// Normalized cosine-power directional lobe over the forward half-plane [-pi/2, pi/2].
float DirectionalLobe(float cosTheta, float exponent)
{
    float c = saturate(cosTheta);
    float norm = rsqrt(TauFFT / max(exponent + 0.63661977, 0.5));
    return pow(max(c, 1e-5), exponent) * norm;
}

// Hasselmann (1980) / Horvath (2015) frequency-dependent spreading exponent.
// Swell near the peak frequency stays tightly collimated; short ripples spread broadly.
float SpreadingExponent(float omega, float omegaP, float windSpeed, float swell)
{
    float ratio = omega / max(omegaP, 1e-4);
    float sWind;
    if (ratio <= 1.0)
    {
        sWind = 6.97 * pow(max(ratio, 0.05), 4.06);
    }
    else
    {
        float mu = -2.33 - 1.45 * (windSpeed * omegaP / Gravity - 1.17);
        sWind = 9.77 * pow(ratio, clamp(mu, -4.5, -1.0));
    }
    float sSwell = 16.0 * tanh(omegaP / max(omega, 1e-4)) * (swell * swell);
    // Map Hasselmann s (cos(theta/2)^(2s)) to half-plane cos^p(theta) with p ~= 0.5 * s.
    return clamp(0.48 * (sWind + sSwell), 0.65, 16.0);
}

// JONSWAP spectral density S(omega) with fetch-limited peak enhancement (Horvath 2015).
float JonswapDensity(float omega, float windSpeed, float fetchMeters, out float omegaP)
{
    float u10 = max(windSpeed, 0.5);
    float dimFetch = clamp(Gravity * fetchMeters / (u10 * u10), 100.0, 22000.0);
    float effFetch = dimFetch * (u10 * u10) / Gravity;
    float pmOmegaP = 0.855 * Gravity / u10;
    omegaP = max(pmOmegaP, 22.0 * pow((Gravity * Gravity) / max(u10 * effFetch, 1.0), 1.0 / 3.0));

    float alphaJ = clamp(0.076 * pow((u10 * u10) / max(effFetch * Gravity, 1.0), 0.22), 0.0081, 0.038);
    float omega5 = omega * omega * omega * omega * omega;
    float invRatio = omegaP / max(omega, 1e-4);
    float invRatio4 = invRatio * invRatio * invRatio * invRatio;
    float base = (alphaJ * Gravity * Gravity / max(omega5, 1e-10)) * exp(-1.25 * min(invRatio4, 40.0));

    // Peak enhancement factor gamma = 3.3, normalized gently so RMS amplitude stays well calibrated.
    float sigma = omega <= omegaP ? 0.07 : 0.09;
    float delta = (omega - omegaP) / max(sigma * omegaP, 1e-4);
    float gammaBoost = pow(3.3, exp(-0.5 * min(delta * delta, 60.0)));
    return base * gammaBoost * 0.72;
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

    // Gravity-capillary dispersion relation omega(k) and Jacobian d(omega)/dk.
    float k2 = k * k;
    float omega = sqrt(Gravity * k + SurfaceTensionOverRho * k2 * k);
    float dOmegaDk = (Gravity + 3.0 * SurfaceTensionOverRho * k2) / max(2.0 * omega, 1e-5);

    float2 direction = float2(mode) * (dk / k);
    float2 windLocal = ToLocalXZ(Wind.xy, cascade);
    float alignment = dot(direction, windLocal);

    // Partition into conjugate half-planes strictly symmetrically so h(-k) = conj(h(k)) holds exactly.
    bool isBackward = (alignment < 0.0) || (alignment == 0.0 && (mode.y < 0 || (mode.y == 0 && mode.x < 0)));
    float2 forwardDir = isBackward ? -direction : direction;
    float forwardAlign = max(0.0, dot(forwardDir, windLocal));

    float fetchMeters = (Spectrum.x > 0.0 ? Spectrum.x : 180.0) * 1000.0;
    float swellFactor = saturate(Spectrum.y);
    float omegaP;
    float spectralDensity = JonswapDensity(omega, Wind.z, fetchMeters, omegaP);

    float pPrimary = SpreadingExponent(omega, omegaP, Wind.z, swellFactor);
    float dPrimary = DirectionalLobe(forwardAlign, pPrimary);

    // Short capillary/gravity waves gain slight cross-wind isotropy from turbulent wind gusts.
    float shortMix = smoothstep(2.5, 14.0, omega / max(omegaP, 1e-4)) * 0.22;
    float directional = lerp(dPrimary, 1.0 / 3.14159265, shortMix);

    // Optional secondary cross-swell lobe (distant ocean swell arriving at an oblique angle).
    float crossWeight = saturate(Spectrum.z);
    if (crossWeight > 0.001)
    {
        float sa, ca;
        sincos(Spectrum.w, sa, ca);
        float2 crossWind = float2(
            windLocal.x * ca - windLocal.y * sa,
            windLocal.x * sa + windLocal.y * ca);
        float crossAlign = dot(forwardDir, crossWind);
        if (crossAlign > 0.0)
        {
            float swellOmegaP = omegaP * 0.84;
            float swellSigma = 0.22;
            float swellDelta = (omega - swellOmegaP) / max(swellSigma * swellOmegaP, 1e-4);
            float swellEnvelope = exp(-0.5 * min(swellDelta * swellDelta, 40.0));
            float dCross = DirectionalLobe(crossAlign, 9.0 + 6.0 * swellFactor);
            directional = lerp(directional, dCross, crossWeight * swellEnvelope);
        }
        else
        {
            directional *= (1.0 - 0.35 * crossWeight * smoothstep(2.0, 0.7, omega / max(omegaP, 1e-4)));
        }
    }

    float variance = spectralDensity * (dOmegaDk / k) * directional * band * dk * dk;

    // Only the downwind half-plane carries independent modes. The opposite
    // bin reuses its seed and conjugates the result to produce a real height.
    uint2 forwardBin = isBackward ? ((FFTSize - bin) & (FFTSize - 1)) : bin;
    // Keep the phase of existing waves when adding the finest frequency band.
    uint2 wrapped = forwardBin & 255u;
    uint seed = wrapped.x + 256u * (wrapped.y + 256u * cascade);
    if (any(abs(mode) >= 128))
        seed = 0x100000u + forwardBin.x + FFTSize * forwardBin.y;
    float2 random = (float2(HashMode(seed), HashMode(seed ^ 0x91e10da5u)) + 0.5) / 4294967296.0;
    float radius = Wind.w * sqrt(max(0.0, -0.5 * variance * log(max(random.x, 1e-7))));
    float phase = TauFFT * random.y - omega * Simulation.x;
    float2 height;
    sincos(phase, height.y, height.x);
    height *= radius;
    if (isBackward)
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
