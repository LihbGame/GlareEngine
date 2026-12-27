// Both swap-chain modes quantize encoded RGB to ten bits. Use a fixed
// sub-code-value offset so smooth skies do not shimmer between frames.
float3 DitherDisplay10(float3 encoded, float2 position)
{
    float noise = frac(52.982 * frac(dot(position, float2(0.06711056, 0.00583715))));
    return encoded + (noise - 0.5) / 1023.0;
}
