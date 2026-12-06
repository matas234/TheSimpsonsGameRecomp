/**
 * @file        tests/unit/graphics/d3d11_occlusion_query_test.cpp
 * @brief       Unit tests for D3D11 host occlusion queries (including headless WARP draw test)
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>

#if defined(_WIN32) && REX_HAS_D3D11
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <rex/graphics/d3d11/command_processor.h>

TEST_CASE("D3D11 occlusion query normalization and guest struct layout", "[graphics][d3d11]") {
  using CP = rex::graphics::d3d11::D3D11CommandProcessor;

  CHECK(CP::NormalizeOcclusionSamples(0, 1, 1) == 0);
  CHECK(CP::NormalizeOcclusionSamples(0, 2, 2) == 0);
  CHECK(CP::NormalizeOcclusionSamples(256, 1, 1) == 256);
  // 2x2 scale (divisor 4) rounds half-up: (10 + 2) / 4 = 3, (9 + 2) / 4 = 2.
  CHECK(CP::NormalizeOcclusionSamples(10, 2, 2) == 3);
  CHECK(CP::NormalizeOcclusionSamples(9, 2, 2) == 2);
  CHECK(CP::NormalizeOcclusionSamples(1024, 2, 2) == 256);
  // 3x3 scale (divisor 9): (900 + 4) / 9 = 100.
  CHECK(CP::NormalizeOcclusionSamples(900, 3, 3) == 100);

  rex::graphics::xenos::xe_gpu_depth_sample_counts counts{};
  std::memset(&counts, 0xFF, sizeof(counts));
  CP::WriteGuestOcclusionResult(&counts, 256);
  CHECK(uint32_t(counts.Total_A) == 256u);
  CHECK(uint32_t(counts.ZPass_A) == 256u);
  CHECK(uint32_t(counts.Total_B) == 0u);
  CHECK(uint32_t(counts.ZPass_B) == 0u);
  CHECK(uint32_t(counts.ZFail_A) == 0u);
  CHECK(uint32_t(counts.ZFail_B) == 0u);
  CHECK(uint32_t(counts.StencilFail_A) == 0u);
  CHECK(uint32_t(counts.StencilFail_B) == 0u);

  // Clamp values exceeding UINT32_MAX.
  CP::WriteGuestOcclusionResult(&counts, 0x100000005ull);
  CHECK(uint32_t(counts.Total_A) == UINT32_MAX);
  CHECK(uint32_t(counts.ZPass_A) == UINT32_MAX);
}

TEST_CASE("D3D11 WARP occlusion query counts visible vs depth-occluded samples",
          "[graphics][d3d11]") {
  using Microsoft::WRL::ComPtr;
  using CP = rex::graphics::d3d11::D3D11CommandProcessor;

  HMODULE d3d11_mod = LoadLibraryA("d3d11.dll");
  HMODULE compiler_mod = LoadLibraryA("d3dcompiler_47.dll");
  if (!d3d11_mod || !compiler_mod) {
    if (d3d11_mod)
      FreeLibrary(d3d11_mod);
    if (compiler_mod)
      FreeLibrary(compiler_mod);
    SKIP("d3d11.dll or d3dcompiler_47.dll unavailable");
  }

  auto create_device = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(
      GetProcAddress(d3d11_mod, "D3D11CreateDevice"));
  using D3DCompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*,
                                        ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**,
                                        ID3DBlob**);
  auto compile = reinterpret_cast<D3DCompileFn>(GetProcAddress(compiler_mod, "D3DCompile"));
  REQUIRE(create_device != nullptr);
  REQUIRE(compile != nullptr);

  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
  HRESULT hr = create_device(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1,
                             D3D11_SDK_VERSION, device.GetAddressOf(), nullptr,
                             context.GetAddressOf());
  REQUIRE(SUCCEEDED(hr));

  // Create 16x16 color + depth targets.
  D3D11_TEXTURE2D_DESC rt_desc = {};
  rt_desc.Width = 16;
  rt_desc.Height = 16;
  rt_desc.MipLevels = 1;
  rt_desc.ArraySize = 1;
  rt_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  rt_desc.SampleDesc.Count = 1;
  rt_desc.BindFlags = D3D11_BIND_RENDER_TARGET;
  ComPtr<ID3D11Texture2D> rt_tex;
  ComPtr<ID3D11RenderTargetView> rtv;
  REQUIRE(SUCCEEDED(device->CreateTexture2D(&rt_desc, nullptr, rt_tex.GetAddressOf())));
  REQUIRE(SUCCEEDED(device->CreateRenderTargetView(rt_tex.Get(), nullptr, rtv.GetAddressOf())));

  D3D11_TEXTURE2D_DESC ds_desc = rt_desc;
  ds_desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
  ds_desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
  ComPtr<ID3D11Texture2D> ds_tex;
  ComPtr<ID3D11DepthStencilView> dsv;
  REQUIRE(SUCCEEDED(device->CreateTexture2D(&ds_desc, nullptr, ds_tex.GetAddressOf())));
  REQUIRE(SUCCEEDED(device->CreateDepthStencilView(ds_tex.Get(), nullptr, dsv.GetAddressOf())));

  const char* hlsl = R"(
    float4 VSMain(uint id : SV_VertexID) : SV_Position {
      float2 pos = float2((id == 1) ? 3.0 : -1.0, (id == 2) ? 3.0 : -1.0);
      return float4(pos, 0.5, 1.0);
    }
    float4 PSMain() : SV_Target { return float4(1, 0, 0, 1); }
  )";
  ComPtr<ID3DBlob> vs_blob, ps_blob, err_blob;
  REQUIRE(SUCCEEDED(compile(hlsl, std::strlen(hlsl), nullptr, nullptr, nullptr, "VSMain", "vs_4_0",
                            0, 0, vs_blob.GetAddressOf(), err_blob.GetAddressOf())));
  REQUIRE(SUCCEEDED(compile(hlsl, std::strlen(hlsl), nullptr, nullptr, nullptr, "PSMain", "ps_4_0",
                            0, 0, ps_blob.GetAddressOf(), err_blob.GetAddressOf())));
  ComPtr<ID3D11VertexShader> vs;
  ComPtr<ID3D11PixelShader> ps;
  REQUIRE(SUCCEEDED(device->CreateVertexShader(vs_blob->GetBufferPointer(),
                                               vs_blob->GetBufferSize(), nullptr, vs.GetAddressOf())));
  REQUIRE(SUCCEEDED(device->CreatePixelShader(ps_blob->GetBufferPointer(),
                                              ps_blob->GetBufferSize(), nullptr, ps.GetAddressOf())));

  D3D11_DEPTH_STENCIL_DESC dss_desc = {};
  dss_desc.DepthEnable = TRUE;
  dss_desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
  dss_desc.DepthFunc = D3D11_COMPARISON_LESS;
  ComPtr<ID3D11DepthStencilState> dss;
  REQUIRE(SUCCEEDED(device->CreateDepthStencilState(&dss_desc, dss.GetAddressOf())));

  D3D11_RASTERIZER_DESC rs_desc = {};
  rs_desc.FillMode = D3D11_FILL_SOLID;
  rs_desc.CullMode = D3D11_CULL_NONE;
  ComPtr<ID3D11RasterizerState> rs;
  REQUIRE(SUCCEEDED(device->CreateRasterizerState(&rs_desc, rs.GetAddressOf())));

  D3D11_QUERY_DESC qdesc = {};
  qdesc.Query = D3D11_QUERY_OCCLUSION;
  ComPtr<ID3D11Query> query;
  REQUIRE(SUCCEEDED(device->CreateQuery(&qdesc, query.GetAddressOf())));

  D3D11_VIEWPORT vp = {0.0f, 0.0f, 16.0f, 16.0f, 0.0f, 1.0f};
  ID3D11RenderTargetView* rtvs[] = {rtv.Get()};
  context->OMSetRenderTargets(1, rtvs, dsv.Get());
  context->OMSetDepthStencilState(dss.Get(), 0);
  context->RSSetState(rs.Get());
  context->RSSetViewports(1, &vp);
  context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  context->VSSetShader(vs.Get(), nullptr, 0);
  context->PSSetShader(ps.Get(), nullptr, 0);

  auto run_query = [&](float clear_depth) -> uint64_t {
    context->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, clear_depth, 0);
    context->Begin(query.Get());
    context->Draw(3, 0);
    context->End(query.Get());
    context->Flush();
    uint64_t samples = UINT64_MAX;
    HRESULT qhr = S_FALSE;
    while ((qhr = context->GetData(query.Get(), &samples, sizeof(samples), 0)) == S_FALSE) {
    }
    REQUIRE(SUCCEEDED(qhr));
    return samples;
  };

  // Case 1: clear depth = 1.0, triangle at z = 0.5 -> all 16*16 = 256 pixels pass!
  const uint64_t visible_samples = run_query(1.0f);
  CHECK(visible_samples == 256u);
  rex::graphics::xenos::xe_gpu_depth_sample_counts guest_visible{};
  CP::WriteGuestOcclusionResult(&guest_visible, CP::NormalizeOcclusionSamples(visible_samples, 1, 1));
  CHECK(uint32_t(guest_visible.ZPass_A) == 256u);

  // Case 2: clear depth = 0.2, triangle at z = 0.5 -> 0 pixels pass (fully occluded)!
  const uint64_t occluded_samples = run_query(0.2f);
  CHECK(occluded_samples == 0u);
  rex::graphics::xenos::xe_gpu_depth_sample_counts guest_occluded{};
  CP::WriteGuestOcclusionResult(&guest_occluded, CP::NormalizeOcclusionSamples(occluded_samples, 1, 1));
  CHECK(uint32_t(guest_occluded.ZPass_A) == 0u);

  query.Reset();
  rs.Reset();
  dss.Reset();
  ps.Reset();
  vs.Reset();
  dsv.Reset();
  ds_tex.Reset();
  rtv.Reset();
  rt_tex.Reset();
  context.Reset();
  device.Reset();
  FreeLibrary(compiler_mod);
  FreeLibrary(d3d11_mod);
}

#endif  // defined(_WIN32) && REX_HAS_D3D11
