#ifdef __spirv__
[[vk::binding(0, 0)]]
#endif
Texture2D<float4> Material : register(t0);
#ifdef __spirv__
[[vk::binding(1, 0)]]
#endif
SamplerState LinearSampler : register(s0);

struct Varyings
{
    float4 Position : SV_Position;
    float3 ViewPosition : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    float2 UV : TEXCOORD2;
};

float3 EncodeSRGB(float3 linearColor)
{
    return lerp(12.92 * linearColor, 1.055 * pow(linearColor, 1.0 / 2.4) - 0.055,
        step(0.0031308, linearColor));
}

// Derive the tangent frame from screen gradients, retaining mirrored UVs.
float3 PerturbNormal(float3 p, float3 n, float2 uv, float2 xy)
{
    float3 dpdx = ddx(p), dpdy = ddy(p);
    float2 duvdx = ddx(uv), duvdy = ddy(uv);
    float3 t = cross(dpdy, n) * duvdx.x + cross(n, dpdx) * duvdy.x;
    float3 b = cross(dpdy, n) * duvdx.y + cross(n, dpdx) * duvdy.y;
    float scale = rsqrt(max(1e-20, max(dot(t, t), dot(b, b))));
    // The framebuffer Y axis points down in both backends.
    return normalize(n * sqrt(max(0.0001, 1.0 - dot(xy, xy))) - scale * (t * xy.x + b * xy.y));
}

float3 Fresnel(float3 f0, float cosine)
{
    return f0 + (1.0 - f0) * pow(1.0 - saturate(cosine), 5.0);
}

float3 DirectLight(float3 n, float3 v, float3 l, float3 diffuse, float3 f0, float roughness)
{
    float3 h = normalize(v + l);
    float nv = saturate(dot(n, v));
    float nl = saturate(dot(n, l));
    float nh = saturate(dot(n, h));
    float alpha = roughness * roughness;
    float a2 = alpha * alpha;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float distribution = a2 / (3.14159 * d * d);
    float visibility = 0.5 / max(0.001, nl * lerp(nv, 1.0, alpha) + nv * lerp(nl, 1.0, alpha));
    float3 f = Fresnel(f0, dot(h, v));
    return nl * ((1.0 - f) * diffuse / 3.14159 + distribution * visibility * f);
}

float4 main(Varyings input) : SV_Target0
{
    float2 uv = input.UV * float2(1.0, 0.5);
    float4 base = Material.Sample(LinearSampler, uv);
    float4 packed = Material.Sample(LinearSampler, uv + float2(0.0, 0.5));
    // Undo the sRGB view conversion for the lower half's linear data.
    float3 surface = EncodeSRGB(packed.rgb);
    float3 n = PerturbNormal(input.ViewPosition, normalize(input.Normal), input.UV, surface.xy * 2.0 - 1.0);
    float3 v = normalize(-input.ViewPosition);
    float3 diffuse = base.rgb * (1.0 - surface.z);
    float3 f0 = lerp(0.04, base.rgb, surface.z);
    float roughness = clamp(packed.a, 0.22, 1.0);

    float3 key = normalize(float3(-0.55, 0.85, 0.65));
    float3 rim = normalize(float3(0.8, 0.5, -0.65));
    float3 color = float3(4.5, 4.1, 3.7) * DirectLight(n, v, key, diffuse, f0, roughness)
                 + float3(1.6, 3.4, 5.8) * DirectLight(n, v, rim, diffuse, f0, roughness);

    // Approximate a studio sky and two strip lights in reflection space.
    float3 r = reflect(-v, n);
    float3 environment = lerp(float3(0.13, 0.10, 0.09), float3(0.64, 0.79, 1.02), smoothstep(-0.25, 0.8, r.y));
    float strips = pow(saturate(abs(r.x)), lerp(34.0, 4.0, roughness));
    environment += strips * float3(1.6, 1.8, 2.1) * (1.0 - roughness);
    color += base.a * (diffuse * (0.42 + 0.21 * n.y) + environment * Fresnel(f0, dot(n, v)));

    color = saturate((color * (2.51 * color + 0.03)) / (color * (2.43 * color + 0.59) + 0.14));
    return float4(EncodeSRGB(color), 1.0);
}
