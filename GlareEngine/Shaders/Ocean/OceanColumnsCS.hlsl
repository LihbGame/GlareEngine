#include "OceanFFT.hlsli"

Texture2D<float4> RowSpectrum : register(t0);
RWTexture2D<float4> Displacement : register(u0);

[numthreads(FFTSize, 1, 1)]
void main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint2 bin = uint2(group.x, lane);
    float4 spatial = InverseFFT(lane, RowSpectrum[bin]);
    uint cascade = (uint)Simulation.z;
    // Nonlinear crest sharpening. Subtract the expected offset to keep mean sea level stable.
    // The derivative stays positive even for the largest UI setting.
    float3 d = spatial.xzy;
    float sigma = max(1e-4, float3(0.0056 * Wind.z * Wind.z, 0.071, 0.0096)[cascade] * Wind.w);
    float bend = sqrt(d.y * d.y + 0.36 * sigma * sigma) - 1.02 * sigma;
    d.y += Lengths.w * bend;

    // Windward-leeward wave asymmetry: lean elevated crests gently downwind so
    // front (lee) faces steepen and break ahead of gentler windward back slopes.
    if (cascade < 2u && Appearance.w > 0.001 && Lengths.w > 0.001)
    {
        float2 windLocal = ToLocalXZ(Wind.xy, cascade);
        float boundedHeight = tanh(d.y / (2.4 * sigma)) * (2.4 * sigma);
        float cascadeScale = cascade == 0u ? 1.0 : 0.65;
        float lean = 0.24 * Appearance.w * Lengths.w * cascadeScale * boundedHeight;
        d.xz += windLocal * lean;
    }

    Displacement[bin] = float4(d, 0.0);
}
