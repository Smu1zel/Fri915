// MS-PL. Shaders for d3d11-check.c, compiled into d3d11-check.h for level 9_1.
Texture2D image : register(t0);
SamplerState point_sampler : register(s0);
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vs(float2 pos : POSITION, float2 uv : TEXCOORD0)
{
    V v;
    v.pos = float4(pos, 0.5, 1);
    v.uv = uv;
    return v;
}
float4 ps(V v) : SV_Target { return image.Sample(point_sampler, v.uv); }
