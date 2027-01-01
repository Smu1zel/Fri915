// MS-PL. Shaders of speed-check.cpp. sm3-shaders.ps1 speed-shaders compiles them.
float4x4 Place : register(c0);
float4 Lights[4] : register(c4); // Directions
sampler2D Picture : register(s0);

struct MODEL { float4 Position : POSITION; float4 Color : COLOR0; float2 Uv : TEXCOORD0; };

// Four lights for each vertex
MODEL vs_lit(float4 Position : POSITION, float3 Normal : NORMAL, float2 Uv : TEXCOORD0)
{
   MODEL o;
   o.Position = mul(Position, Place);
   float Light = 0.1;
   [unroll] for (int i = 0; i < 4; ++i)
   {
      const float d = saturate(dot(Normal, normalize(Lights[i].xyz - Position.xyz)));
      Light += d * d * Lights[i].w;
   }
   o.Color = float4(Light, Light * 0.5, 0.25, 1);
   o.Uv = Uv;
   return o;
}

float4 ps_plain(float4 Color : COLOR0) : COLOR { return Color; }

// Arithmetic only. The result of every step is needed by the next one.
float4 ps_work(float2 Uv : TEXCOORD0) : COLOR
{
   float4 c = float4(Uv, 1 - Uv);
   [unroll] for (int i = 0; i < 24; ++i) c = c.yzwx * c * 0.5 + float4(0.3, 0.2, 0.4, 0.1);
   return c;
}

// Nine samples of a texture
float4 ps_blur(float2 Uv : TEXCOORD0) : COLOR
{
   float4 c = 0;
   [unroll] for (int y = -1; y <= 1; ++y)
      [unroll] for (int x = -1; x <= 1; ++x) c += tex2D(Picture, Uv + float2(x, y) / 256);
   return c / 9;
}
