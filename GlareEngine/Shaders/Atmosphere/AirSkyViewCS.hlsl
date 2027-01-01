#include "Scattering.hlsli"

[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
    if (any(pixel >= uint2(SkyViewSize)))
        return;
    float2 uv = pixel / (SkyViewSize - 1.0);
    float3 ray = AirDirection(float2(uv.x, 0.5 + 0.5 * uv.y));
    float span = AirBoundary(EyeKm, ray.y);
    float3 radiance = 0.0;
    float3 viewT = 1.0;
    float last = 0.0;
    [loop]
    for (int i = 1; i <= 24; ++i)
    {
        float u = i / 24.0;
        float end = span * u * u;
        IntegrateSegment(ray, last, end, radiance, viewT);
        last = end;
    }
    Result[pixel] = float4(radiance, 1.0);
}
