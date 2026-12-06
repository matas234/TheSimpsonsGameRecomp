// Clean-room HLSL shader for The Simpsons Game Native Renderer (Scene Pass).
// Supports textured cel-shading, vertex colors, reversed-Z depth, and GPU character skinning.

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
  float4 g_object_meta;  // x = object_id, y = alpha_cutout, z = unlit, w = bone_offset
  float4 g_skin_meta;    // x = bone_count (0 = static, >0 = skinned)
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
