#include "OceanFFT.hlsli"

Texture2D<float4> RowSpectrum : register(t0);
RWTexture2D<float4> Displacement : register(u0);

[numthreads(FFTSize, 1, 1)]
void main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint2 bin = uint2(group.x, lane);
    float4 spatial = InverseFFT(lane, RowSpectrum[bin]);
    // Nonlinear crest sharpening. Subtract the expected offset to keep mean sea level stable.
    // The derivative stays positive even for the largest UI setting.
    float3 d = spatial.xzy;
    float sigma = float3(0.0056 * Wind.z * Wind.z, 0.071, 0.0096)[(uint)Simulation.z] * Wind.w;
    float bend = sqrt(d.y * d.y + 0.36 * sigma * sigma) - 1.02 * sigma;
    d.y += Lengths.w * bend;
    Displacement[bin] = float4(d, 0.0);
}
