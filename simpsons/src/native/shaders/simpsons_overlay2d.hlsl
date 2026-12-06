// Clean-room Pass 3 2D HUD / Font / Canvas overlay shader for The Simpsons Game
// Native RW4.5 Renderer. Renders crisp display-space 2D quads directly onto the
// R10G10B10A2_UNORM guest output after Pass 2 (no ink outlines or tone-mapping)
// with automatic 16:9 safe-zone centering on ultrawide displays.

cbuffer Overlay2DCB : register(b0) {
  float4 g_viewport_map;  // xy = 1/raster_w, 1/raster_h; zw = scale_x, scale_y
  float4 g_viewport_off;  // xy = offset_x, offset_y; zw = reserved
};

Texture2D<float4> g_overlay_tex : register(t0);
SamplerState g_overlay_sampler : register(s0);

struct VsIn {
  float2 pos : POSITION;
  float2 uv : TEXCOORD0;
  float4 color : COLOR0;
};

struct VsOut {
  float4 pos : SV_POSITION;
  float2 uv : TEXCOORD0;
  float4 color : COLOR0;
};

VsOut vs_overlay2d(VsIn input) {
  VsOut o;
  float2 norm = input.pos * g_viewport_map.xy;
  float2 mapped = norm * g_viewport_map.zw + g_viewport_off.xy;
  o.pos = float4(mapped.x * 2.0f - 1.0f, 1.0f - mapped.y * 2.0f, 0.0f, 1.0f);
  o.uv = input.uv;
  o.color = input.color;
  return o;
}

float4 ps_overlay2d(VsOut input) : SV_Target0 {
  float4 texel = g_overlay_tex.Sample(g_overlay_sampler, input.uv);
  float4 out_c = texel * input.color;
  if (out_c.a <= 0.002f) {
    discard;
  }
  return out_c;
}
