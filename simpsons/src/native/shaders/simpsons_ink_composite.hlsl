// Clean-room HLSL shader for The Simpsons Game Native Renderer (Ink Outline & Tone-Map Composite).
// Samples the HDR scene target (t0) and packed Normal/ObjectID edge buffer (t1) to draw
// resolution-independent Simpsons cartoon ink outlines and output to R10G10B10A2_UNORM.

cbuffer CompositeCB : register(b0) {
  float4 g_texel_size;   // xy = 1/width, 1/height, z = ink_strength (0=off, 1=hard), w = debug_mode
  float4 g_ink_color;    // rgb = ink color (default black), a = exposure
};

Texture2D<float4> g_hdr_scene : register(t0);
Texture2D<float4> g_edge_buf  : register(t1);
SamplerState g_linear_clamp   : register(s0);

struct VsOutput {
  float4 pos : SV_POSITION;
  float2 uv : TEXCOORD0;
};

VsOutput vs_fullscreen(uint vid : SV_VertexID) {
  VsOutput o;
  float2 uv = float2((vid << 1) & 2, vid & 2);
  o.uv = uv;
  o.pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
  return o;
}

float3 ToneMapSoft(float3 c) {
  c = max(c, 0.0f) * g_ink_color.a;
  // Gentle filmic shoulder preserving vibrant Springfield cartoon primaries,
  // followed by linear -> sRGB gamma encode for R10G10B10A2_UNORM presentation.
  float3 mapped = saturate(c / (1.0f + c * 0.20f));
  return pow(max(mapped, 0.0f), 1.0f / 2.2f);
}

float4 ps_composite(VsOutput input) : SV_Target0 {
  float2 uv = input.uv;
  float2 dx = float2(g_texel_size.x, 0.0f);
  float2 dy = float2(0.0f, g_texel_size.y);

  float4 hdr = g_hdr_scene.Sample(g_linear_clamp, uv);
  float4 e_c = g_edge_buf.Sample(g_linear_clamp, uv);

  // Debug mode 1: visualize edge/normal buffer directly
  if (g_texel_size.w > 0.5f && g_texel_size.w < 1.5f) {
    return float4(e_c.rgb, 1.0f);
  }

  float edge_mask = 0.0f;
  if (g_texel_size.z > 0.001f) {
    float4 e_r = g_edge_buf.Sample(g_linear_clamp, uv + dx);
    float4 e_l = g_edge_buf.Sample(g_linear_clamp, uv - dx);
    float4 e_u = g_edge_buf.Sample(g_linear_clamp, uv - dy);
    float4 e_d = g_edge_buf.Sample(g_linear_clamp, uv + dy);

    // Object ID boundary detection (matches simpsons_edge semantics)
    float id_diff = max(max(abs(e_r.a - e_c.a), abs(e_l.a - e_c.a)),
                        max(abs(e_u.a - e_c.a), abs(e_d.a - e_c.a)));
    float id_edge = smoothstep(0.0015f, 0.0045f, id_diff);

    // Crease normal discontinuity detection for interior cartoon ink lines
    float n_diff = length(e_r.rgb - e_l.rgb) + length(e_u.rgb - e_d.rgb);
    float n_edge = smoothstep(0.55f, 0.95f, n_diff) * 0.75f;

    edge_mask = saturate(max(id_edge, n_edge)) * saturate(g_texel_size.z);
  }

  // Debug mode 2: visualize ink mask only
  if (g_texel_size.w >= 1.5f) {
    return float4(edge_mask.xxx, 1.0f);
  }

  float3 color = ToneMapSoft(hdr.rgb);
  color = lerp(color, g_ink_color.rgb, edge_mask);
  return float4(color, 1.0f);
}
