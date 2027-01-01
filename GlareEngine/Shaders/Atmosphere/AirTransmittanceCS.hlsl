#include "Medium.hlsli"
RWTexture2D<float4> Result : register(u0);

[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
    float2 uv = pixel / (TransmissionSize - 1.0);
    float h = uv.y * uv.y * TopKm;
    float y = lerp(HorizonCosine(h), 1.0, uv.x * uv.x);
    float span = AirBoundary(h, y);
    float3 depth = 0.0;
    float last = 0.0;
    [loop]
    for (int i = 1; i <= 48; ++i)
    {
        float u = i / 48.0;
        float end = u * u * span;
        depth += SampleMedium(AirHeight(h, y, (last + end) * 0.5)).Extinction * (end - last);
        last = end;
    }
    Result[pixel] = float4(exp(-depth), 1.0);
}
