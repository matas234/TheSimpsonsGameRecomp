// Clean-room HLSL shader for The Simpsons Game Native Renderer (Scene Pass).
// Compiled offline with DXC to SPIR-V (Vulkan/MoltenVK) and D3D12 SM 5.1.
// Binding convention (matches nrhi::BindingLayout + DXC -fvk-b-shift 0 0 -fvk-t-shift 16 0 -fvk-s-shift 0 1):
//   b0: FrameCB  (viewProj, cameraPos, sunDir, skyColor, groundColor)
//   b1: DrawCB   (world matrix, materialColor, objectIdAndFlags)

cbuffer FrameCB : register(b0) {
  row_major float4x4 g_view_proj;
  float4 g_camera_pos;
  float4 g_sun_dir;       // xyz = normalized sun dir, w = cel_bands
  float4 g_sky_color;     // rgb = sky ambient, w = rim_strength
  float4 g_ground_color;  // rgb = ground bounce, w = time_sec
};

cbuffer DrawCB : register(b1) {
  row_major float4x4 g_world;
  float4 g_base_color;    // rgba material tint
  float4 g_object_meta;   // x = normalized object_id (0..1), y = alpha_cutout, z = unlit, w = reserved
};

struct VsInput {
  float3 pos : POSITION;
  float3 normal : NORMAL;
  float2 uv : TEXCOORD0;
};

struct VsOutput {
  float4 clip_pos : SV_POSITION;
  float3 world_pos : TEXCOORD0;
  float3 world_normal : TEXCOORD1;
  float2 uv : TEXCOORD2;
};

struct PsOutput {
  float4 hdr_color : SV_Target0;
  float4 edge_data : SV_Target1;  // rgb = encoded normal, a = packed object ID
};

VsOutput vs_main(VsInput input) {
  VsOutput o;
  float4 wp = mul(float4(input.pos, 1.0f), g_world);
  o.world_pos = wp.xyz;
  o.clip_pos = mul(wp, g_view_proj);
  float3 wn = mul(float4(input.normal, 0.0f), g_world).xyz;
  float len = length(wn);
  o.world_normal = len > 1e-5f ? (wn / len) : float3(0.0f, 1.0f, 0.0f);
  o.uv = input.uv;
  return o;
}

PsOutput ps_main(VsOutput input) {
  float3 N = normalize(input.world_normal);
  float3 L = normalize(g_sun_dir.xyz);
  float3 V = normalize(g_camera_pos.xyz - input.world_pos);

  // Two-tone Simpsons cel-shading ramp with soft anti-aliased transition
  float ndotl = dot(N, L);
  float cel = smoothstep(0.02f, 0.14f, ndotl);
  float hemi = 0.5f * N.y + 0.5f;
  float3 ambient = lerp(g_ground_color.rgb, g_sky_color.rgb, hemi);

  // Subtle cartoon rim highlight on lit silhouette edges
  float rim = pow(saturate(1.0f - abs(dot(N, V))), 3.0f) * saturate(ndotl + 0.35f) * g_sky_color.w;

  float3 albedo = g_base_color.rgb;
  float3 lit = albedo * (ambient * 0.55f + lerp(0.52f, 1.15f, cel) * float3(1.02f, 0.99f, 0.92f)) +
               rim * float3(1.0f, 0.96f, 0.85f);
  float3 final_rgb = lerp(lit, albedo, saturate(g_object_meta.z));

  PsOutput o;
  o.hdr_color = float4(final_rgb, g_base_color.a);
  o.edge_data = float4(N * 0.5f + 0.5f, g_object_meta.x);
  return o;
}
