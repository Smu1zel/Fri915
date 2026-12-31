// MS-PL. Shaders of sm3-check.c. Turned into sm3-shaders.h by sm3-shaders.ps1.
sampler2D image : register(s0);

struct vertex { float4 pos : POSITION; float4 color : COLOR0; float2 uv : TEXCOORD0; };

// Positions in pixels, c0 = {2 / width, -2 / height, -1 - 1 / width, 1 + 1 / height}
float4 scale : register(c0);
float4 place(float3 p) { return float4(p.x * scale.x + scale.z, p.y * scale.y + scale.w, p.z, 1); }

vertex vs_plain(float3 pos : POSITION, float4 color : COLOR0, float2 uv : TEXCOORD0)
{
   vertex v = {place(pos), color, uv};
   return v;
}

// Stream 1 moves each copy and gives it a color.
vertex vs_copies(float3 pos : POSITION, float2 uv : TEXCOORD0, float2 move : TEXCOORD1, float4 color : COLOR0)
{
   vertex v = {place(pos + float3(move, 0)), color, uv};
   return v;
}

// The height of the vertex comes from a texture.
sampler2D heights : register(s0);
vertex vs_heights(float3 pos : POSITION, float4 color : COLOR0, float2 uv : TEXCOORD0)
{
   const float h = tex2Dlod(heights, float4(uv, 0, 0)).r;
   vertex v = {place(pos + float3(0, h, 0)), color, uv};
   return v;
}

// A loop over constants by a counted register
float4 table[16] : register(c16);
int rounds : register(i0);
vertex vs_loop(float3 pos : POSITION, float4 color : COLOR0, float2 uv : TEXCOORD0)
{
   float4 sum = 0;
   for (int i = 0; i < rounds; i++) sum += table[i];
   vertex v = {place(pos), sum, uv};
   return v;
}

struct many { float4 pos : POSITION; float4 a[10] : TEXCOORD0; };
many vs_many(float3 pos : POSITION, float4 color : COLOR0, float2 uv : TEXCOORD0)
{
   many v;
   v.pos = place(pos);
   for (int i = 0; i < 10; i++) v.a[i] = float4(i == 0, i == 3, i == 9, 1) * color;
   return v;
}

float4 c1 : register(c1);
float4 ps_color(float4 color : COLOR0) : COLOR { return color; }
float4 ps_image(float2 uv : TEXCOORD0) : COLOR { return tex2D(image, uv) * c1; }
float4 ps_many(float4 a[10] : TEXCOORD0) : COLOR { return a[0] + a[3] + a[9] + a[5] * 0; }

// A quarter each: left or right half by the screen position, the side, and the slope of a coordinate
float4 ps_place(float4 pos : VPOS, float side : VFACE, float2 uv : TEXCOORD0) : COLOR
{
   return float4(pos.x < 128 ? 1 : .25, side > 0 ? .5 : .75, abs(ddx(uv.x)) * 32, 1);
}

// The number of rounds depends on the pixel, and every one reads the texture.
float4 ps_rounds(float4 pos : VPOS) : COLOR
{
   float4 sum = 0;
   const int n = (int)(pos.x / 32);
   [loop] for (int i = 0; i < 32; i++) {
      [branch] if (i >= n) break;
      sum += tex2Dlod(image, float4(.5, .5, 0, 0)) / 16;
   }
   return float4(sum.rgb, 1);
}

struct four { float4 a : COLOR0; float4 b : COLOR1; float4 c : COLOR2; float4 d : COLOR3; };
four ps_four(float4 color : COLOR0)
{
   four f = {float4(1, 0, 0, 1) * color, float4(0, 1, 0, 1) * color, float4(0, 0, 1, 1) * color, float4(1, 1, 0, 1) * color};
   return f;
}

// A shadow map: the third coordinate is compared.
float4 ps_shadow(float2 uv : TEXCOORD0) : COLOR { return tex2Dproj(image, float4(uv, .5, 1)); }

// More than the 512 instructions that shader model 2 has at best
float4 ps_long(float4 color : COLOR0) : COLOR
{
   float4 v = color;
   [unroll] for (int i = 0; i < 700; i++) v = v.yzxw * float4(1.01, .99, 1, 1) + (i % 2 ? c1 : -c1);
   return v;
}
