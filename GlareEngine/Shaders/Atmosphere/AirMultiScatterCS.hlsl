#include "Medium.hlsli"
Texture2D<float4> Transmittance : register(t0);
RWTexture2D<float4> Result : register(u0);

// Isotropic higher orders, following Hillaire (EGSR 2020, section 5.5).
[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
    float2 uv = pixel / 31.0;
    float h = max(0.001, TopKm * uv.y * uv.y);
    float sunY = 2.0 * uv.x - 1.0;
    float3 incoming = 0.0;
    float3 feedback = 0.0;
    const int directions = 32;
    [loop]
    for (int i = 0; i < directions; ++i)
    {
        float y = (i + 0.5) * (2.0 / directions) - 1.0;
        float mu = y * sunY + cos(i * 2.39996323) * sqrt((1.0 - y * y) * (1.0 - sunY * sunY));
        float span = AirBoundary(h, y);
        float3 viewT = 1.0;
        float last = 0.0;
        [loop]
        for (int j = 1; j <= 16; ++j)
        {
            float u = j / 16.0;
            float end = span * u * u;
            float t = (last + end) * 0.5;
            float altitude = AirHeight(h, y, t);
            float localY = ((EarthKm + h) * sunY + t * mu) / (EarthKm + altitude);
            Medium m = SampleMedium(altitude);
            float3 segment = exp(-m.Extinction * (end - last));
            float3 weight = viewT * (1.0 - segment) * (m.Rayleigh + m.Mie) / m.Extinction;
            incoming += weight * LightTransmission(Transmittance, altitude, localY) / (4.0 * AirPi);
            feedback += weight;
            viewT *= segment;
            last = end;
        }
        if (y < HorizonCosine(h))
        {
            float localY = ((EarthKm + h) * sunY + span * mu) / EarthKm;
            incoming += viewT * (0.2 / AirPi) * saturate(localY) * LightTransmission(Transmittance, 0, localY);
        }
    }
    Result[pixel] = float4(incoming / max(0.01, directions - feedback), 1.0);
}
