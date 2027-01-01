#include "Scattering.hlsli"

// March once per direction. Pack depth planes vertically for ColorBuffer.
[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
    if (any(pixel >= uint2(AirSize)))
        return;
    float3 ray = AirDirection(pixel / (AirSize - 1.0));
    float3 radiance = 0.0;
    float3 viewT = 1.0;
    float last = 0.0;
    [loop]
    for (int z = 0; z < AirSlices; ++z)
    {
        float u = float(z) / (AirSlices - 1);
        float end = MaxAirDistance * u * u;
        IntegrateSegment(ray, last, end, radiance, viewT);
        // Average transmittance matches the single alpha used for HDR blending.
        Result[pixel + uint2(0, z * AirSize.y)] = float4(radiance, dot(viewT, 1.0 / 3.0));
        last = end;
    }
}
