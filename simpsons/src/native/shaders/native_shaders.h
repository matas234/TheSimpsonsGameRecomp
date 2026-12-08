#pragma once
/**
 * @file        native/shaders/native_shaders.h
 * @brief       Clean-room HLSL (D3D12) and GLSL 450 (Vulkan) shaders for the
 *              Simpsons Game data-driven native scene renderer (textured cel,
 *              GPU character skinning, reversed-Z directional shadow maps,
 *              alpha-blended transparency, and ink-outline composite)
 */

namespace simpsons::native::shaders {

// ============================================================================
// Scene & Shadow Passes (Reversed-Z Textured Cel + GPU Skinning + 4-Tap PCF)
// ============================================================================

inline constexpr char kSceneHlsl[] = R"HLSL(
cbuffer FrameCB : register(b0) {
  row_major float4x4 g_view_proj;
  row_major float4x4 g_light_view_proj;
  float4 g_camera_pos;
  float4 g_sun_dir;      // xyz = sun direction, w = shadow_strength (0=off, >0=on)
  float4 g_sky_color;    // rgb = sky ambient, w = rim_strength
  float4 g_ground_color; // rgb = ground ambient, w = shadow_texel_size (1/shadow_dim)
};

cbuffer DrawCB : register(b1) {
  row_major float4x4 g_world;
  float4 g_base_color;
  float4 g_object_meta;   // x = object_id (0..1), y = alpha_cutout, z = unlit, w = bone_offset
  float4 g_skin_meta;     // x = bone_count (0=static, >0=skinned), y = detail_has_alpha
  float4 g_detail_params; // xy = uv_scale, z = strength (>0 = active), w = mode
  float4 g_detail_tint;   // rgb = tint, w = coord_mode
  float4 g_detail_bias;   // rgb = neutral/bias, w = reserved
};

struct BoneMat {
  float4 r0;
  float4 r1;
  float4 r2;
  float4 r3;
};

Texture2D<float4> g_albedo : register(t0);
StructuredBuffer<BoneMat> g_bones : register(t1);
Texture2D<float> g_shadow_map : register(t2);
Texture2D<float4> g_detail : register(t3);
SamplerState g_albedo_sampler : register(s0);
SamplerComparisonState g_shadow_sampler : register(s1);

struct VsInput {
  float3 pos : POSITION;
  float3 normal : NORMAL;
  float2 uv : TEXCOORD0;
  float4 weights : BLENDWEIGHT;
  uint4 indices : BLENDINDICES;
  float4 color : COLOR0;
  float2 uv1 : TEXCOORD1;
};

struct VsOutput {
  float4 clip_pos : SV_POSITION;
  float3 world_pos : TEXCOORD0;
  float3 world_normal : TEXCOORD1;
  float2 uv : TEXCOORD2;
  float4 vtx_flags : TEXCOORD3;
  float4 shadow_clip : TEXCOORD4;
  float2 uv1 : TEXCOORD5;
};

struct PsOutput {
  float4 hdr_color : SV_Target0;
  float4 edge_data : SV_Target1;
};

float3 MulBonePos(BoneMat m, float3 p) {
  return p.x * m.r0.xyz + p.y * m.r1.xyz + p.z * m.r2.xyz + m.r3.xyz;
}

float3 MulBoneDir(BoneMat m, float3 n) {
  return n.x * m.r0.xyz + n.y * m.r1.xyz + n.z * m.r2.xyz;
}

void ApplySkinning(VsInput input, out float3 out_pos, out float3 out_nrm) {
  out_pos = input.pos;
  out_nrm = input.normal;
  uint bone_count = uint(g_skin_meta.x + 0.5f);
  if (bone_count > 0u) {
    uint base_bone = uint(g_object_meta.w + 0.5f);
    float4 w = input.weights;
    float wsum = w.x + w.y + w.z + w.w;
    if (wsum > 1e-4f) {
      w /= wsum;
      uint4 idx = min(input.indices, uint4(bone_count - 1u, bone_count - 1u,
                                           bone_count - 1u, bone_count - 1u));
      BoneMat m0 = g_bones[base_bone + idx.x];
      BoneMat m1 = g_bones[base_bone + idx.y];
      BoneMat m2 = g_bones[base_bone + idx.z];
      BoneMat m3 = g_bones[base_bone + idx.w];
      out_pos = MulBonePos(m0, input.pos) * w.x + MulBonePos(m1, input.pos) * w.y +
                MulBonePos(m2, input.pos) * w.z + MulBonePos(m3, input.pos) * w.w;
      out_nrm = MulBoneDir(m0, input.normal) * w.x + MulBoneDir(m1, input.normal) * w.y +
                MulBoneDir(m2, input.normal) * w.z + MulBoneDir(m3, input.normal) * w.w;
    }
  }
}

float4 vs_shadow(VsInput input) : SV_POSITION {
  float3 local_pos, local_nrm;
  ApplySkinning(input, local_pos, local_nrm);
  float4 wp = mul(float4(local_pos, 1.0f), g_world);
  return mul(wp, g_light_view_proj);
}

VsOutput vs_main(VsInput input) {
  VsOutput o;
  float3 local_pos, local_nrm;
  ApplySkinning(input, local_pos, local_nrm);

  float4 wp = mul(float4(local_pos, 1.0f), g_world);
  o.world_pos = wp.xyz;
  o.clip_pos = mul(wp, g_view_proj);
  float3 wn = mul(float4(local_nrm, 0.0f), g_world).xyz;
  float len = length(wn);
  o.world_normal = len > 1e-5f ? (wn / len) : float3(0.0f, 1.0f, 0.0f);
  o.uv = input.uv;
  o.uv1 = input.uv1;
  o.vtx_flags = input.color;
  // Normal-offset shadow coordinates to eliminate self-shadow acne.
  float4 swp = float4(wp.xyz + o.world_normal * 0.04f, 1.0f);
  o.shadow_clip = mul(swp, g_light_view_proj);
  return o;
}

float SampleShadowPcf(float4 shadow_clip) {
  if (g_sun_dir.w <= 0.001f || abs(shadow_clip.w) < 1e-5f) {
    return 1.0f;
  }
  float3 ndc = shadow_clip.xyz / shadow_clip.w;
  float2 suv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
  if (suv.x <= 0.01f || suv.x >= 0.99f || suv.y <= 0.01f || suv.y >= 0.99f ||
      ndc.z <= 0.001f || ndc.z >= 0.999f) {
    return 1.0f;
  }
  float t = g_ground_color.w;
  float cmp_z = ndc.z + 0.0004f;  // Reversed-Z: closer to light = larger Z
  float vis = 0.0f;
  vis += g_shadow_map.SampleCmpLevelZero(g_shadow_sampler, suv + float2(-t, -t), cmp_z);
  vis += g_shadow_map.SampleCmpLevelZero(g_shadow_sampler, suv + float2( t, -t), cmp_z);
  vis += g_shadow_map.SampleCmpLevelZero(g_shadow_sampler, suv + float2(-t,  t), cmp_z);
  vis += g_shadow_map.SampleCmpLevelZero(g_shadow_sampler, suv + float2( t,  t), cmp_z);
  return lerp(1.0f, vis * 0.25f, saturate(g_sun_dir.w));
}

PsOutput ps_main(VsOutput input) {
  float4 texel = g_albedo.Sample(g_albedo_sampler, input.uv);
  float alpha = texel.a * g_base_color.a;
  if (g_object_meta.y > 0.001f && alpha < g_object_meta.y) {
    discard;
  }

  float3 N = normalize(input.world_normal);
  float3 L = normalize(g_sun_dir.xyz);
  float3 V = normalize(g_camera_pos.xyz - input.world_pos);

  float ndotl = dot(N, L);
  float shadow_vis = SampleShadowPcf(input.shadow_clip);
  float cel = smoothstep(0.02f, 0.14f, ndotl) * shadow_vis;
  float hemi = 0.5f * N.y + 0.5f;
  float3 ambient = lerp(g_ground_color.rgb, g_sky_color.rgb, hemi);
  // Clean eye shading: EA marks eye vertices with vertex color red >= 0.9 to suppress rim shading.
  float eye_suppress = step(0.9f, input.vtx_flags.r);
  float rim = pow(saturate(1.0f - abs(dot(N, V))), 3.0f) * saturate(ndotl + 0.35f) *
              g_sky_color.w * (1.0f - eye_suppress) * shadow_vis;

  float3 base_srgb = texel.rgb;
  if (g_detail_params.z > 0.001f) {
    float2 det_uv;
    if (g_detail_tint.w > 0.5f) {
      float3 an = abs(N);
      float2 world_uv = (an.y >= an.x && an.y >= an.z) ? input.world_pos.xz
                      : (an.x >= an.z)                 ? input.world_pos.zy
                                                       : input.world_pos.xy;
      det_uv = world_uv * g_detail_params.xy;
    } else {
      det_uv = input.uv * g_detail_params.xy;
    }
    float4 det = g_detail.Sample(g_albedo_sampler, det_uv);
    float strength = saturate(g_detail_params.z);
    float3 mod_col = saturate(base_srgb * (det.rgb * 2.0f));
    base_srgb = lerp(base_srgb, mod_col, strength);
  }
  float3 tex_linear = pow(max(base_srgb, 0.0001f), 2.2f);
  float3 albedo = tex_linear * g_base_color.rgb;
  float3 lit = albedo * (ambient * 0.28f + lerp(0.46f, 0.96f, cel) * float3(1.02f, 0.99f, 0.94f)) +
               rim * 0.50f * float3(1.0f, 0.97f, 0.88f);
  float3 final_rgb = lerp(lit, albedo, saturate(g_object_meta.z));

  PsOutput o;
  o.hdr_color = float4(final_rgb, alpha);
  o.edge_data = float4(N * 0.5f + 0.5f, g_object_meta.x);
  return o;
}
)HLSL";

inline constexpr char kShadowVsGlsl[] = R"GLSL(
#version 450

layout(set = 0, binding = 0, std140) uniform FrameCB {
  mat4 g_view_proj;
  mat4 g_light_view_proj;
  vec4 g_camera_pos;
  vec4 g_sun_dir;
  vec4 g_sky_color;
  vec4 g_ground_color;
};

layout(set = 0, binding = 1, std140) uniform DrawCB {
  mat4 g_world;
  vec4 g_base_color;
  vec4 g_object_meta;
  vec4 g_skin_meta;
  vec4 g_detail_params;
  vec4 g_detail_tint;
  vec4 g_detail_bias;
};

struct BoneMat {
  vec4 r0;
  vec4 r1;
  vec4 r2;
  vec4 r3;
};

layout(set = 0, binding = 17, std430) readonly buffer BonePalette {
  BoneMat g_bones[];
};

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_weights;
layout(location = 4) in uvec4 in_indices;
layout(location = 5) in vec4 in_color;
layout(location = 6) in vec2 in_uv1;

vec3 MulBonePos(BoneMat m, vec3 p) {
  return p.x * m.r0.xyz + p.y * m.r1.xyz + p.z * m.r2.xyz + m.r3.xyz;
}

void main() {
  vec3 local_pos = in_pos;
  uint bone_count = uint(g_skin_meta.x + 0.5);
  if (bone_count > 0u) {
    uint base_bone = uint(g_object_meta.w + 0.5);
    vec4 w = in_weights;
    float wsum = w.x + w.y + w.z + w.w;
    if (wsum > 1e-4) {
      w /= wsum;
      uvec4 idx = min(in_indices, uvec4(bone_count - 1u));
      BoneMat m0 = g_bones[base_bone + idx.x];
      BoneMat m1 = g_bones[base_bone + idx.y];
      BoneMat m2 = g_bones[base_bone + idx.z];
      BoneMat m3 = g_bones[base_bone + idx.w];
      local_pos = MulBonePos(m0, in_pos) * w.x + MulBonePos(m1, in_pos) * w.y +
                  MulBonePos(m2, in_pos) * w.z + MulBonePos(m3, in_pos) * w.w;
    }
  }
  vec4 wp = g_world * vec4(local_pos, 1.0);
  gl_Position = g_light_view_proj * wp;
}
)GLSL";

inline constexpr char kSceneVsGlsl[] = R"GLSL(
#version 450

layout(set = 0, binding = 0, std140) uniform FrameCB {
  mat4 g_view_proj;
  mat4 g_light_view_proj;
  vec4 g_camera_pos;
  vec4 g_sun_dir;
  vec4 g_sky_color;
  vec4 g_ground_color;
};

layout(set = 0, binding = 1, std140) uniform DrawCB {
  mat4 g_world;
  vec4 g_base_color;
  vec4 g_object_meta;
  vec4 g_skin_meta;
  vec4 g_detail_params;
  vec4 g_detail_tint;
  vec4 g_detail_bias;
};

struct BoneMat {
  vec4 r0;
  vec4 r1;
  vec4 r2;
  vec4 r3;
};

layout(set = 0, binding = 17, std430) readonly buffer BonePalette {
  BoneMat g_bones[];
};

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_weights;
layout(location = 4) in uvec4 in_indices;
layout(location = 5) in vec4 in_color;
layout(location = 6) in vec2 in_uv1;

layout(location = 0) out vec3 out_world_pos;
layout(location = 1) out vec3 out_world_normal;
layout(location = 2) out vec2 out_uv;
layout(location = 3) out vec4 out_vtx_flags;
layout(location = 4) out vec4 out_shadow_clip;
layout(location = 5) out vec2 out_uv1;

vec3 MulBonePos(BoneMat m, vec3 p) {
  return p.x * m.r0.xyz + p.y * m.r1.xyz + p.z * m.r2.xyz + m.r3.xyz;
}

vec3 MulBoneDir(BoneMat m, vec3 n) {
  return n.x * m.r0.xyz + n.y * m.r1.xyz + n.z * m.r2.xyz;
}

void main() {
  vec3 local_pos = in_pos;
  vec3 local_nrm = in_normal;

  uint bone_count = uint(g_skin_meta.x + 0.5);
  if (bone_count > 0u) {
    uint base_bone = uint(g_object_meta.w + 0.5);
    vec4 w = in_weights;
    float wsum = w.x + w.y + w.z + w.w;
    if (wsum > 1e-4) {
      w /= wsum;
      uvec4 idx = min(in_indices, uvec4(bone_count - 1u));
      BoneMat m0 = g_bones[base_bone + idx.x];
      BoneMat m1 = g_bones[base_bone + idx.y];
      BoneMat m2 = g_bones[base_bone + idx.z];
      BoneMat m3 = g_bones[base_bone + idx.w];
      local_pos = MulBonePos(m0, in_pos) * w.x + MulBonePos(m1, in_pos) * w.y +
                  MulBonePos(m2, in_pos) * w.z + MulBonePos(m3, in_pos) * w.w;
      local_nrm = MulBoneDir(m0, in_normal) * w.x + MulBoneDir(m1, in_normal) * w.y +
                  MulBoneDir(m2, in_normal) * w.z + MulBoneDir(m3, in_normal) * w.w;
    }
  }

  vec4 wp = g_world * vec4(local_pos, 1.0);
  out_world_pos = wp.xyz;
  gl_Position = g_view_proj * wp;
  vec3 wn = (g_world * vec4(local_nrm, 0.0)).xyz;
  float len = length(wn);
  out_world_normal = len > 1e-5 ? (wn / len) : vec3(0.0, 1.0, 0.0);
  out_uv = in_uv;
  out_uv1 = in_uv1;
  out_vtx_flags = in_color;
  vec4 swp = vec4(wp.xyz + out_world_normal * 0.04, 1.0);
  out_shadow_clip = g_light_view_proj * swp;
}
)GLSL";

inline constexpr char kScenePsGlsl[] = R"GLSL(
#version 450

layout(set = 0, binding = 0, std140) uniform FrameCB {
  mat4 g_view_proj;
  mat4 g_light_view_proj;
  vec4 g_camera_pos;
  vec4 g_sun_dir;
  vec4 g_sky_color;
  vec4 g_ground_color;
};

layout(set = 0, binding = 1, std140) uniform DrawCB {
  mat4 g_world;
  vec4 g_base_color;
  vec4 g_object_meta;
  vec4 g_skin_meta;
  vec4 g_detail_params;
  vec4 g_detail_tint;
  vec4 g_detail_bias;
};

layout(set = 0, binding = 16) uniform texture2D g_albedo;
layout(set = 0, binding = 18) uniform texture2D g_shadow_map;
layout(set = 0, binding = 19) uniform texture2D g_detail;
layout(set = 1, binding = 0) uniform sampler g_albedo_sampler;
layout(set = 1, binding = 1) uniform samplerShadow g_shadow_sampler;

layout(location = 0) in vec3 in_world_pos;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_vtx_flags;
layout(location = 4) in vec4 in_shadow_clip;
layout(location = 5) in vec2 in_uv1;

layout(location = 0) out vec4 out_hdr_color;
layout(location = 1) out vec4 out_edge_data;

float SampleShadowPcf(vec4 shadow_clip) {
  if (g_sun_dir.w <= 0.001 || abs(shadow_clip.w) < 1e-5) {
    return 1.0;
  }
  vec3 ndc = shadow_clip.xyz / shadow_clip.w;
  vec2 suv = vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
  if (suv.x <= 0.01 || suv.x >= 0.99 || suv.y <= 0.01 || suv.y >= 0.99 ||
      ndc.z <= 0.001 || ndc.z >= 0.999) {
    return 1.0;
  }
  float t = g_ground_color.w;
  float cmp_z = ndc.z + 0.0004;
  float vis = 0.0;
  vis += texture(sampler2DShadow(g_shadow_map, g_shadow_sampler), vec3(suv + vec2(-t, -t), cmp_z));
  vis += texture(sampler2DShadow(g_shadow_map, g_shadow_sampler), vec3(suv + vec2( t, -t), cmp_z));
  vis += texture(sampler2DShadow(g_shadow_map, g_shadow_sampler), vec3(suv + vec2(-t,  t), cmp_z));
  vis += texture(sampler2DShadow(g_shadow_map, g_shadow_sampler), vec3(suv + vec2( t,  t), cmp_z));
  return mix(1.0, vis * 0.25, clamp(g_sun_dir.w, 0.0, 1.0));
}

void main() {
  vec4 texel = texture(sampler2D(g_albedo, g_albedo_sampler), in_uv);
  float alpha = texel.a * g_base_color.a;
  if (g_object_meta.y > 0.001 && alpha < g_object_meta.y) {
    discard;
  }

  vec3 N = normalize(in_world_normal);
  vec3 L = normalize(g_sun_dir.xyz);
  vec3 V = normalize(g_camera_pos.xyz - in_world_pos);

  float ndotl = dot(N, L);
  float shadow_vis = SampleShadowPcf(in_shadow_clip);
  float cel = smoothstep(0.02, 0.14, ndotl) * shadow_vis;
  float hemi = 0.5 * N.y + 0.5;
  vec3 ambient = mix(g_ground_color.rgb, g_sky_color.rgb, hemi);
  float eye_suppress = step(0.9, in_vtx_flags.r);
  float rim = pow(clamp(1.0 - abs(dot(N, V)), 0.0, 1.0), 3.0) *
              clamp(ndotl + 0.35, 0.0, 1.0) * g_sky_color.w * (1.0 - eye_suppress) * shadow_vis;

  vec3 base_srgb = texel.rgb;
  if (g_detail_params.z > 0.001) {
    vec2 det_uv;
    if (g_detail_tint.w > 0.5) {
      vec3 an = abs(N);
      vec2 world_uv = (an.y >= an.x && an.y >= an.z) ? in_world_pos.xz
                    : (an.x >= an.z)                 ? in_world_pos.zy
                                                     : in_world_pos.xy;
      det_uv = world_uv * g_detail_params.xy;
    } else {
      det_uv = in_uv * g_detail_params.xy;
    }
    vec4 det = texture(sampler2D(g_detail, g_albedo_sampler), det_uv);
    float strength = clamp(g_detail_params.z, 0.0, 1.0);
    vec3 mod_col = clamp(base_srgb * (det.rgb * 2.0), 0.0, 1.0);
    base_srgb = mix(base_srgb, mod_col, strength);
  }
  vec3 tex_linear = pow(max(base_srgb, vec3(0.0001)), vec3(2.2));
  vec3 albedo = tex_linear * g_base_color.rgb;
  vec3 lit = albedo * (ambient * 0.28 + mix(0.46, 0.96, cel) * vec3(1.02, 0.99, 0.94)) +
             rim * 0.50 * vec3(1.0, 0.97, 0.88);
  vec3 final_rgb = mix(lit, albedo, clamp(g_object_meta.z, 0.0, 1.0));

  out_hdr_color = vec4(final_rgb, alpha);
  out_edge_data = vec4(N * 0.5 + 0.5, g_object_meta.x);
}
)GLSL";

// ============================================================================
// Ink-Outline & ACES Tone-Map Composite Pass -> Guest Output (R10G10B10A2)
// ============================================================================

inline constexpr char kCompositeHlsl[] = R"HLSL(
cbuffer CompositeCB : register(b0) {
  float4 g_texel_size;  // xy = 1/width, 1/height; z = ink_strength; w = debug_view
  float4 g_ink_color;   // rgb = ink color, a = exposure
};

Texture2D<float4> g_hdr : register(t0);
Texture2D<float4> g_edge : register(t1);
SamplerState g_linear_clamp : register(s0);

struct VsOut {
  float4 pos : SV_POSITION;
  float2 uv : TEXCOORD0;
};

VsOut vs_fullscreen(uint id : SV_VertexID) {
  VsOut o;
  float2 uv = float2((id << 1) & 2, id & 2);
  o.uv = uv;
  o.pos = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.0f, 1.0f);
  return o;
}

float3 AcesFilm(float3 x) {
  const float a = 2.51f;
  const float b = 0.03f;
  const float c = 2.43f;
  const float d = 0.59f;
  const float e = 0.14f;
  return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float4 ps_composite(VsOut input) : SV_Target0 {
  float2 uv = input.uv;
  float2 t = g_texel_size.xy;
  float3 hdr = g_hdr.Sample(g_linear_clamp, uv).rgb;
  float4 c = g_edge.Sample(g_linear_clamp, uv);

  if (g_texel_size.w > 0.5f && g_texel_size.w < 1.5f) {
    return float4(c.rgb, 1.0f);
  }

  float4 l = g_edge.Sample(g_linear_clamp, uv + float2(-t.x, 0.0f));
  float4 r = g_edge.Sample(g_linear_clamp, uv + float2( t.x, 0.0f));
  float4 u = g_edge.Sample(g_linear_clamp, uv + float2(0.0f, -t.y));
  float4 d = g_edge.Sample(g_linear_clamp, uv + float2(0.0f,  t.y));

  float id_diff = max(max(abs(c.a - l.a), abs(c.a - r.a)),
                      max(abs(c.a - u.a), abs(c.a - d.a)));
  float n_diff = max(max(length(c.rgb - l.rgb), length(c.rgb - r.rgb)),
                     max(length(c.rgb - u.rgb), length(c.rgb - d.rgb)));

  float id_edge = smoothstep(0.002f, 0.006f, id_diff);
  float n_edge = smoothstep(0.28f, 0.55f, n_diff);
  float ink = saturate(max(id_edge, n_edge * 0.7f)) * g_texel_size.z;

  if (g_texel_size.w >= 1.5f) {
    return float4(ink.xxx, 1.0f);
  }

  float3 mapped = AcesFilm(hdr * g_ink_color.a);
  float3 srgb = pow(saturate(mapped), 1.0f / 2.2f);
  float3 out_rgb = lerp(srgb, g_ink_color.rgb, ink);
  return float4(out_rgb, 1.0f);
}
)HLSL";

inline constexpr char kCompositeVsGlsl[] = R"GLSL(
#version 450

layout(location = 0) out vec2 out_uv;

void main() {
  vec2 uv = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  out_uv = uv;
  gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
}
)GLSL";

inline constexpr char kCompositePsGlsl[] = R"GLSL(
#version 450

layout(set = 0, binding = 0, std140) uniform CompositeCB {
  vec4 g_texel_size;
  vec4 g_ink_color;
};

layout(set = 0, binding = 16) uniform texture2D g_tex[2];
layout(set = 1, binding = 0) uniform sampler g_linear_clamp;

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

vec3 AcesFilm(vec3 x) {
  const float a = 2.51;
  const float b = 0.03;
  const float c = 2.43;
  const float d = 0.59;
  const float e = 0.14;
  return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
  vec2 uv = in_uv;
  vec2 t = g_texel_size.xy;
  vec3 hdr = texture(sampler2D(g_tex[0], g_linear_clamp), uv).rgb;
  vec4 c = texture(sampler2D(g_tex[1], g_linear_clamp), uv);

  if (g_texel_size.w > 0.5 && g_texel_size.w < 1.5) {
    out_color = vec4(c.rgb, 1.0);
    return;
  }

  vec4 l = texture(sampler2D(g_tex[1], g_linear_clamp), uv + vec2(-t.x, 0.0));
  vec4 r = texture(sampler2D(g_tex[1], g_linear_clamp), uv + vec2( t.x, 0.0));
  vec4 u = texture(sampler2D(g_tex[1], g_linear_clamp), uv + vec2(0.0, -t.y));
  vec4 d = texture(sampler2D(g_tex[1], g_linear_clamp), uv + vec2(0.0,  t.y));

  float id_diff = max(max(abs(c.a - l.a), abs(c.a - r.a)),
                      max(abs(c.a - u.a), abs(c.a - d.a)));
  float n_diff = max(max(length(c.rgb - l.rgb), length(c.rgb - r.rgb)),
                     max(length(c.rgb - u.rgb), length(c.rgb - d.rgb)));

  float id_edge = smoothstep(0.002, 0.006, id_diff);
  float n_edge = smoothstep(0.28, 0.55, n_diff);
  float ink = clamp(max(id_edge, n_edge * 0.7), 0.0, 1.0) * g_texel_size.z;

  if (g_texel_size.w >= 1.5) {
    out_color = vec4(vec3(ink), 1.0);
    return;
  }

  vec3 mapped = AcesFilm(hdr * g_ink_color.a);
  vec3 srgb = pow(clamp(mapped, 0.0, 1.0), vec3(1.0 / 2.2));
  vec3 out_rgb = mix(srgb, g_ink_color.rgb, ink);
  out_color = vec4(out_rgb, 1.0);
}
)GLSL";

// ============================================================================
// Pass 3: Native 2D HUD / Font / Canvas Overlay -> Guest Output (R10G10B10A2)
// Renders crisp display-space 2D quads after Pass 2 (no ink/tone-map) with
// automatic 16:9 safe-zone centering on ultrawide displays.
// ============================================================================

inline constexpr char kOverlay2DHlsl[] = R"HLSL(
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
)HLSL";

inline constexpr char kOverlay2DVsGlsl[] = R"GLSL(
#version 450

layout(set = 0, binding = 0, std140) uniform Overlay2DCB {
  vec4 g_viewport_map;
  vec4 g_viewport_off;
};

layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color;

void main() {
  vec2 norm = in_pos * g_viewport_map.xy;
  vec2 mapped = norm * g_viewport_map.zw + g_viewport_off.xy;
  gl_Position = vec4(mapped.x * 2.0 - 1.0, 1.0 - mapped.y * 2.0, 0.0, 1.0);
  out_uv = in_uv;
  out_color = in_color;
}
)GLSL";

inline constexpr char kOverlay2DPsGlsl[] = R"GLSL(
#version 450

layout(set = 0, binding = 16) uniform texture2D g_overlay_tex;
layout(set = 1, binding = 0) uniform sampler g_overlay_sampler;

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main() {
  vec4 texel = texture(sampler2D(g_overlay_tex, g_overlay_sampler), in_uv);
  vec4 out_c = texel * in_color;
  if (out_c.a <= 0.002) {
    discard;
  }
  out_color = out_c;
}
)GLSL";

}  // namespace simpsons::native::shaders
