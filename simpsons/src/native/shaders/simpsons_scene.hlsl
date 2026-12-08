// Clean-room HLSL shader for The Simpsons Game data-driven native scene renderer
// (Textured cel-shading + 4-bone GPU skinning + reversed-Z 4-tap PCF directional shadow map).

cbuffer FrameCB : register(b0) {
  row_major float4x4 g_view_proj;
  row_major float4x4 g_light_view_proj;
  float4 g_camera_pos;
  float4 g_sun_dir;      // xyz = sun direction, w = shadow_strength
  float4 g_sky_color;    // rgb = sky ambient, w = rim_strength
  float4 g_ground_color; // rgb = ground ambient, w = shadow_texel_size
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
  float cmp_z = ndc.z + 0.0004f;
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
  float3 lit = albedo * (ambient * 0.24f + lerp(0.54f, 1.06f, cel) * float3(1.02f, 0.99f, 0.94f)) +
               rim * 0.45f * float3(1.0f, 0.97f, 0.88f);
  float3 final_rgb = lerp(lit, albedo, saturate(g_object_meta.z));

  PsOutput o;
  o.hdr_color = float4(final_rgb, alpha);
  o.edge_data = float4(N * 0.5f + 0.5f, g_object_meta.x);
  return o;
}
