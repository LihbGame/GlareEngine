struct Camera
{
    float4 ViewX;
    float4 ViewY;
    float4 ViewZ;
    float4 Projection;
};

#ifdef __spirv__
[[vk::push_constant]] ConstantBuffer<Camera> View;
#else
ConstantBuffer<Camera> View : register(b0);
#endif

struct Vertex
{
    float3 Position : POSITION;
    float3 Normal : NORMAL;
    float2 UV : TEXCOORD0;
};

struct Varyings
{
    float4 Position : SV_Position;
    float3 ViewPosition : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    float2 UV : TEXCOORD2;
};

Varyings main(Vertex input)
{
    Varyings output;
    float4 p = float4(input.Position, 1.0);
    float3 v = float3(dot(View.ViewX, p), dot(View.ViewY, p), dot(View.ViewZ, p));
    output.ViewPosition = v;
    output.Normal = mul(float3x3(View.ViewX.xyz, View.ViewY.xyz, View.ViewZ.xyz), input.Normal);
    output.UV = input.UV;
    output.Position = float4(v.xy * View.Projection.xy, -v.z * View.Projection.z + View.Projection.w, -v.z);
    return output;
}
