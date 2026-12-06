#pragma once
/**
 * @file        native/shaders/native_shaders.h
 * @brief       Clean-room HLSL (D3D12) and GLSL 450 (Vulkan) shaders for the
 *              Simpsons Game data-driven native scene renderer (textured cel,
 *              GPU character skinning, reversed-Z, and ink-outline composite)
 */

namespace simpsons::native::shaders {

// ============================================================================
// Scene Pass (Reversed-Z Textured Cel + GPU Skinning -> MRT0 HDR, MRT1 Edge)
// ============================================================================

inline constexpr char kSceneHlsl[] = R"HLSL(
cbuffer FrameCB : register(b0) {
  row_major float4x4 g_view_proj;
  float4 g_camera_pos;
  float4 g_sun_dir;
  float4 g_sky_color;
  float4 g_ground_color;
};

cbuffer DrawCB : register(b1) {
  row_major float4x4 g_world;
  float4 g_base_color;
  float4 g_object_meta;  // x = object_id (0..1), y = alpha_cutout, z = unlit, w = bone_offset
  float4 g_skin_meta;    // x = bone_count (0=static, >0=skinned), yzw = reserved
};

struct BoneMat {
  float4 r0;
  float4 r1;
  float4 r2;
  float4 r3;
};

Texture2D<float4> g_albedo : register(t0);
StructuredBuffer<BoneMat> g_bones : register(t1);
SamplerState g_albedo_sampler : register(s0);

struct VsInput {
  float3 pos : POSITION;
  float3 normal : NORMAL;
  float2 uv : TEXCOORD0;
  float4 weights : BLENDWEIGHT;
  uint4 indices : BLENDINDICES;
  float4 color : COLOR0;
};

struct VsOutput {
  float4 clip_pos : SV_POSITION;
  float3 world_pos : TEXCOORD0;
  float3 world_normal : TEXCOORD1;
  float2 uv : TEXCOORD2;
  float4 vtx_color : TEXCOORD3;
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

VsOutput vs_main(VsInput input) {
  VsOutput o;
  float3 local_pos = input.pos;
  float3 local_nrm = input.normal;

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
      local_pos = MulBonePos(m0, input.pos) * w.x + MulBonePos(m1, input.pos) * w.y +
                  MulBonePos(m2, input.pos) * w.z + MulBonePos(m3, input.pos) * w.w;
      local_nrm = MulBoneDir(m0, input.normal) * w.x + MulBoneDir(m1, input.normal) * w.y +
                  MulBoneDir(m2, input.normal) * w.z + MulBoneDir(m3, input.normal) * w.w;
    }
  }

  float4 wp = mul(float4(local_pos, 1.0f), g_world);
  o.world_pos = wp.xyz;
  o.clip_pos = mul(wp, g_view_proj);
  float3 wn = mul(float4(local_nrm, 0.0f), g_world).xyz;
  float len = length(wn);
  o.world_normal = len > 1e-5f ? (wn / len) : float3(0.0f, 1.0f, 0.0f);
  o.uv = input.uv;
  o.vtx_color = input.color;
  return o;
}

PsOutput ps_main(VsOutput input) {
  float4 texel = g_albedo.Sample(g_albedo_sampler, input.uv);
  float alpha = texel.a * g_base_color.a * input.vtx_color.a;
  if (g_object_meta.y > 0.001f && alpha < g_object_meta.y) {
    discard;
  }

  float3 N = normalize(input.world_normal);
  float3 L = normalize(g_sun_dir.xyz);
  float3 V = normalize(g_camera_pos.xyz - input.world_pos);

  float ndotl = dot(N, L);
  float cel = smoothstep(0.02f, 0.14f, ndotl);
  float hemi = 0.5f * N.y + 0.5f;
  float3 ambient = lerp(g_ground_color.rgb, g_sky_color.rgb, hemi);
  float rim = pow(saturate(1.0f - abs(dot(N, V))), 3.0f) * saturate(ndotl + 0.35f) * g_sky_color.w;

  float3 albedo = texel.rgb * g_base_color.rgb * input.vtx_color.rgb;
  float3 lit = albedo * (ambient * 0.55f + lerp(0.52f, 1.15f, cel) * float3(1.02f, 0.99f, 0.92f)) +
               rim * float3(1.0f, 0.96f, 0.85f);
  float3 final_rgb = lerp(lit, albedo, saturate(g_object_meta.z));

  PsOutput o;
  o.hdr_color = float4(final_rgb, alpha);
  o.edge_data = float4(N * 0.5f + 0.5f, g_object_meta.x);
  return o;
}
)HLSL";

inline constexpr char kSceneVsGlsl[] = R"GLSL(
#version 450

layout(set = 0, binding = 0, std140) uniform FrameCB {
  mat4 g_view_proj;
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

layout(location = 0) out vec3 out_world_pos;
layout(location = 1) out vec3 out_world_normal;
layout(location = 2) out vec2 out_uv;
layout(location = 3) out vec4 out_vtx_color;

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
  out_vtx_color = in_color;
}
)GLSL";

inline constexpr char kScenePsGlsl[] = R"GLSL(
#version 450

layout(set = 0, binding = 0, std140) uniform FrameCB {
  mat4 g_view_proj;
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
};

layout(set = 0, binding = 16) uniform texture2D g_albedo;
layout(set = 1, binding = 0) uniform sampler g_albedo_sampler;

layout(location = 0) in vec3 in_world_pos;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_vtx_color;

layout(location = 0) out vec4 out_hdr_color;
layout(location = 1) out vec4 out_edge_data;

void main() {
  vec4 texel = texture(sampler2D(g_albedo, g_albedo_sampler), in_uv);
  float alpha = texel.a * g_base_color.a * in_vtx_color.a;
  if (g_object_meta.y > 0.001 && alpha < g_object_meta.y) {
    discard;
  }

  vec3 N = normalize(in_world_normal);
  vec3 L = normalize(g_sun_dir.xyz);
  vec3 V = normalize(g_camera_pos.xyz - in_world_pos);

  float ndotl = dot(N, L);
  float cel = smoothstep(0.02, 0.14, ndotl);
  float hemi = 0.5 * N.y + 0.5;
  vec3 ambient = mix(g_ground_color.rgb, g_sky_color.rgb, hemi);
  float rim = pow(clamp(1.0 - abs(dot(N, V)), 0.0, 1.0), 3.0) *
              clamp(ndotl + 0.35, 0.0, 1.0) * g_sky_color.w;

  vec3 albedo = texel.rgb * g_base_color.rgb * in_vtx_color.rgb;
  vec3 lit = albedo * (ambient * 0.55 + mix(0.52, 1.15, cel) * vec3(1.02, 0.99, 0.92)) +
             rim * vec3(1.0, 0.96, 0.85);
  vec3 final_rgb = mix(lit, albedo, clamp(g_object_meta.z, 0.0, 1.0));

  out_hdr_color = vec4(final_rgb, alpha);
  out_edge_data = vec4(N * 0.5 + 0.5, g_object_meta.x);
}
)GLSL";

// ============================================================================
// Ink Outline & Tone-Map Composite Pass -> Presenter Guest Output (R10G10B10A2)
// ============================================================================

inline constexpr char kCompositeHlsl[] = R"HLSL(
cbuffer CompositeCB : register(b0) {
  float4 g_texel_size;
  float4 g_ink_color;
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
  return saturate(c / (1.0f + c * 0.25f));
}

float4 ps_composite(VsOutput input) : SV_Target0 {
  float2 uv = input.uv;
  float2 dx = float2(g_texel_size.x, 0.0f);
  float2 dy = float2(0.0f, g_texel_size.y);

  float4 hdr = g_hdr_scene.Sample(g_linear_clamp, uv);
  float4 e_c = g_edge_buf.Sample(g_linear_clamp, uv);

  if (g_texel_size.w > 0.5f && g_texel_size.w < 1.5f) {
    return float4(e_c.rgb, 1.0f);
  }

  float edge_mask = 0.0f;
  if (g_texel_size.z > 0.001f) {
    float4 e_r = g_edge_buf.Sample(g_linear_clamp, uv + dx);
    float4 e_l = g_edge_buf.Sample(g_linear_clamp, uv - dx);
    float4 e_u = g_edge_buf.Sample(g_linear_clamp, uv - dy);
    float4 e_d = g_edge_buf.Sample(g_linear_clamp, uv + dy);

    float id_diff = max(max(abs(e_r.a - e_c.a), abs(e_l.a - e_c.a)),
                        max(abs(e_u.a - e_c.a), abs(e_d.a - e_c.a)));
    float id_edge = smoothstep(0.0015f, 0.0045f, id_diff);

    float n_diff = length(e_r.rgb - e_l.rgb) + length(e_u.rgb - e_d.rgb);
    float n_edge = smoothstep(0.55f, 0.95f, n_diff) * 0.75f;

    edge_mask = saturate(max(id_edge, n_edge)) * saturate(g_texel_size.z);
  }

  if (g_texel_size.w >= 1.5f) {
    return float4(edge_mask.xxx, 1.0f);
  }

  float3 color = ToneMapSoft(hdr.rgb);
  color = lerp(color, g_ink_color.rgb, edge_mask);
  return float4(color, 1.0f);
}
)HLSL";

inline constexpr char kCompositeVsGlsl[] = R"GLSL(
#version 450

layout(location = 0) out vec2 out_uv;

void main() {
  vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
  out_uv = uv;
  gl_Position = vec4(uv * vec2(2.0, -2.0) + vec2(-1.0, 1.0), 0.0, 1.0);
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

vec3 ToneMapSoft(vec3 c) {
  c = max(c, vec3(0.0)) * g_ink_color.a;
  return clamp(c / (vec3(1.0) + c * 0.25), vec3(0.0), vec3(1.0));
}

void main() {
  vec2 uv = in_uv;
  vec2 dx = vec2(g_texel_size.x, 0.0);
  vec2 dy = vec2(0.0, g_texel_size.y);

  vec4 hdr = texture(sampler2D(g_tex[0], g_linear_clamp), uv);
  vec4 e_c = texture(sampler2D(g_tex[1], g_linear_clamp), uv);

  if (g_texel_size.w > 0.5 && g_texel_size.w < 1.5) {
    out_color = vec4(e_c.rgb, 1.0);
    return;
  }

  float edge_mask = 0.0;
  if (g_texel_size.z > 0.001) {
    vec4 e_r = texture(sampler2D(g_tex[1], g_linear_clamp), uv + dx);
    vec4 e_l = texture(sampler2D(g_tex[1], g_linear_clamp), uv - dx);
    vec4 e_u = texture(sampler2D(g_tex[1], g_linear_clamp), uv - dy);
    vec4 e_d = texture(sampler2D(g_tex[1], g_linear_clamp), uv + dy);

    float id_diff = max(max(abs(e_r.a - e_c.a), abs(e_l.a - e_c.a)),
                        max(abs(e_u.a - e_c.a), abs(e_d.a - e_c.a)));
    float id_edge = smoothstep(0.0015, 0.0045, id_diff);

    float n_diff = length(e_r.rgb - e_l.rgb) + length(e_u.rgb - e_d.rgb);
    float n_edge = smoothstep(0.55, 0.95, n_diff) * 0.75;

    edge_mask = clamp(max(id_edge, n_edge), 0.0, 1.0) * clamp(g_texel_size.z, 0.0, 1.0);
  }

  if (g_texel_size.w >= 1.5) {
    out_color = vec4(vec3(edge_mask), 1.0);
    return;
  }

  vec3 color = ToneMapSoft(hdr.rgb);
  color = mix(color, g_ink_color.rgb, edge_mask);
  out_color = vec4(color, 1.0);
}
)GLSL";

}  // namespace simpsons::native::shaders
