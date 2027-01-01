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
    bool clipped = false;
    if (CloudControl.w > 0.0)
    {
        float z = SceneDepth.Load(int3(pixel, 0));
        if (z != Simulation.z)
        {
            float4 world = mul(float4(ndc, z, 1.0), InvViewProj);
            float3 delta = world.xyz / world.w - Eye.xyz;
            float endHeight = Eye.y + delta.y + dot(delta.xz, delta.xz) * (0.5 / PlanetRadius);
            // Both endpoints inside the inner sphere exclude the entire ray.
            if (Eye.y < CloudShape.z && endHeight < CloudShape.z)
            {
                Current[pixel] = float4(0, 0, 0, 1);
                return;
            }
            maxDistance = min(maxDistance, length(delta));
            // A surface beyond the entire shell (e.g. the ocean below)
            // doesn't clip any cloud. Keep jitter and history on these rays.
            clipped = endHeight >= CloudShape.z;
        }
    }
    // Scramble the start of each pixel's temporal sequence independently.
    // A linear screen-space phase prints diagonal lines on thin silhouettes.
    uint hash = pixel.x * 0x8da6b343u ^ pixel.y * 0xd8163841u;
    hash = (hash ^ (hash >> 16)) * 0x7feb352du;
    hash = (hash ^ (hash >> 15)) * 0x846ca68bu;
    // Independent view and light phases keep the shadow samples from
    // moving in lockstep with the view samples across a cloud bank.
    float2 noise = float2(hash >> 16, hash & 0xffffu) * (1.0 / 65536.0);
    // Clipped rays skip history, so keep their per-pixel dither stable.
    float2 jitter = clipped ? noise : frac(noise + CloudFrame.x * float2(0.75487767, 0.56984029));
    float2 moments;
    float4 color = TraceCloud(ray, jitter, false, moments, maxDistance);
    float distance = moments.x;

    bool missed = color.a == 1.0;
    if (!clipped && CloudFrame.y > 0.0 && distance > 0.0)
    {
        float3 previous = Eye.xyz + ray * distance;
        previous.xz -= Wind.xy * (Wind.z * Simulation.y * moments.y);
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
                confidence *= 0.65 * stable;
            // Limit radiance and transmittance together to avoid dark fringes.
            float3 limit = 0.10 + 0.21 * stable + 0.38 * color.rgb;
            float3 delta = abs(history.rgb - color.rgb) / limit;
            float bound = max(1.0, max(delta.r, max(delta.g, delta.b)));
            float accumulation = 0.42 + 0.33 * stable;
            if (CloudNoiseProfile == CauliflowerProfile && CloudAmounts.x > 0.0)
            {
                // Integrate more light samples on steady, opaque faces only.
                float solid = 1.0 - smoothstep(0.02, 0.18, max(color.a, history.a));
                accumulation += 0.14 * solid * stable;
            }
            color = lerp(color, history, confidence * accumulation / bound);
        }
    }
    Current[pixel] = color;
}
