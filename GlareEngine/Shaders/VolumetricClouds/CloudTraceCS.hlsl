#include "CloudMarch.hlsli"

Texture2D<float4> History : register(t2);
Texture2D<float> SceneDepth : register(t3);
SamplerState HistoryClamp : register(s1);
RWTexture2D<float4> Current : register(u0);

[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
    uint2 size;
    Current.GetDimensions(size.x, size.y);
    if (any(pixel >= size))
        return;

    float2 uv = (pixel + 0.5) / size;
    float2 ndc = uv * float2(2, -2) + float2(-1, 1);
    float3 ray = normalize(ViewRay(ndc));
    float maxDistance = TraceLimit;
    bool opaque = false;
    if (CloudControl.w > 0.0)
    {
        float z = SceneDepth.Load(int3(pixel, 0));
        opaque = z != Simulation.z;
        if (opaque)
        {
            float4 world = mul(float4(ndc, z, 1.0), InvViewProj);
            float3 delta = world.xyz / world.w - Eye.xyz;
            // Both endpoints inside the inner sphere exclude the entire ray.
            if (Eye.y < CloudShape.z && Eye.y + delta.y + dot(delta.xz, delta.xz) * (0.5 / PlanetRadius) < CloudShape.z)
            {
                Current[pixel] = float4(0, 0, 0, 1);
                return;
            }
            maxDistance = min(maxDistance, length(delta));
        }
    }
    // Interleaved gradient noise with a low-discrepancy phase over time.
    float noise = frac(52.982 * frac(dot(float2(pixel), float2(0.06711056, 0.00583715))));
    float jitter = frac(noise + CloudFrame.x * 0.61803399);
    float distance;
    float4 color = TraceCloud(ray, opaque ? 0.5 : jitter, false, distance, maxDistance);

    // A jittered ray can miss a thin wisp for a frame. Reproject along the
    // lower part of the shell in that case, but only for small camera motion.
    bool missed = distance == 0.0;
    if (missed && !opaque && CloudFrame.y > 0.0)
    {
        float2 interval = CloudInterval(Eye.y, ray.y);
        if (interval.y > interval.x)
            distance = lerp(interval.x, interval.y, 0.18);
    }
    if (!opaque && CloudFrame.y > 0.0 && distance > 0.0)
    {
        float3 previous = Eye.xyz + ray * distance;
        previous.xz -= Wind.xy * (Wind.z * Simulation.y);
        float4 clip = mul(float4(previous, 1), CloudPrevViewProj);
        float2 prevUV = clip.xy / max(clip.w, 0.001) * float2(0.5, -0.5) + 0.5;
        if (clip.w > 0.0 && all(prevUV > 0.0) && all(prevUV < 1.0))
        {
            float4 history = History.SampleLevel(HistoryClamp, prevUV, 0);
            // Reject disocclusions and bound the energy left by bright rims.
            float motion = length((prevUV - uv) * size);
            float stable = 1.0 - smoothstep(0.8, 8.0, motion);
            float difference = abs(color.a - history.a);
            float confidence = 1.0 - smoothstep(0.06, 0.32 + 0.33 * stable, difference);
            if (missed)
                confidence *= stable;
            // Limit radiance and transmittance together to avoid dark fringes.
            float3 limit = 0.10 + 0.21 * stable + 0.38 * color.rgb;
            float3 delta = abs(history.rgb - color.rgb) / limit;
            float bound = max(1.0, max(delta.r, max(delta.g, delta.b)));
            color = lerp(color, history, confidence * (0.42 + 0.33 * stable) / bound);
        }
    }
    Current[pixel] = color;
}
