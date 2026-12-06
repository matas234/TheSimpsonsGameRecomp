/**
 * @file        tests/unit/graphics/dxbc_parity_test.cpp
 * @brief       Unit tests for DXBC vertex-position sanitization, CF iteration guard,
 *              and Vulkan/D3D12 parity CVar defaults
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3dcompiler.h>
#include <windows.h>
#endif

#include <rex/cvar.h>
#if REX_HAS_D3D11 || REX_HAS_D3D12
#include <rex/graphics/pipeline/shader/dxbc.h>
#include <rex/graphics/pipeline/shader/dxbc_translator.h>
#include <rex/string/buffer.h>
#include <rex/ui/graphics_provider.h>

REXCVAR_DECLARE(int32_t, gpu_shader_max_cf_iterations);
REXCVAR_DECLARE(bool, gpu_sanitize_vertex_position);
REXCVAR_DECLARE(double, gpu_vertex_position_min_abs_w);
REXCVAR_DECLARE(double, gpu_vertex_position_magnitude_limit);
#endif

#if REX_HAS_VULKAN
REXCVAR_DECLARE(bool, native_vertex_buffers);
REXCVAR_DECLARE(bool, native_index_buffers);
REXCVAR_DECLARE(bool, native_texture_uploads);
REXCVAR_DECLARE(bool, native_resolve_buffers);
#endif

#if REX_HAS_D3D12
REXCVAR_DECLARE(bool, d3d12_async_skip_incomplete_frames);
REXCVAR_DECLARE(bool, d3d12_force_422_rgba8_fallback);
#endif

#if REX_HAS_D3D11 || REX_HAS_D3D12
namespace {

// Minimal valid Xenos vertex shader microcode:
// Two packed 48-bit control-flow instructions in 3 host-endian dwords:
//   CF0 = kExecEnd (opcode 2 at bits 44..47 -> 0x2000 in high 16 bits), count = 0
//   CF1 = kNop (all zeros)
constexpr std::array<uint32_t, 3> kMinimalVertexShaderUcode = {
    0x00000000u,
    0x00002000u,
    0x00000000u,
};

bool ContainsDword(const std::vector<uint8_t>& blob, uint32_t needle) {
  if (blob.size() < 4) {
    return false;
  }
  for (size_t i = 0; i + 4 <= blob.size(); i += 4) {
    uint32_t word = 0;
    std::memcpy(&word, blob.data() + i, sizeof(word));
    if (word == needle) {
      return true;
    }
  }
  return false;
}

std::vector<uint8_t> TranslateMinimalVertexShader() {
  rex::graphics::DxbcShader shader(rex::graphics::xenos::ShaderType::kVertex, 0x123456789ABCDEF0ull,
                                   kMinimalVertexShaderUcode.data(),
                                   kMinimalVertexShaderUcode.size(), std::endian::native);
  rex::string::StringBuffer disasm;
  shader.AnalyzeUcode(disasm);

  rex::graphics::DxbcShaderTranslator::Modification mod{};
  mod.vertex.host_vertex_shader_type = rex::graphics::Shader::HostVertexShaderType::kVertex;
  mod.vertex.dynamic_addressable_register_count = 1;

  auto* translation = static_cast<rex::graphics::DxbcShader::DxbcTranslation*>(
      shader.GetOrCreateTranslation(mod.value));
  REQUIRE(translation != nullptr);

  rex::graphics::DxbcShaderTranslator translator(
      rex::ui::GraphicsProvider::GpuVendorID::kNvidia, /*bindless_resources_used=*/true,
      /*edram_rov_used=*/false, /*gamma_render_target_as_unorm8=*/false,
      /*msaa_2x_supported=*/true, /*draw_resolution_scale_x=*/1, /*draw_resolution_scale_y=*/1);
  REQUIRE(translator.TranslateAnalyzedShader(*translation));
  REQUIRE(translation->is_valid());
  return translation->translated_binary();
}

#if defined(_WIN32)
std::string DisassembleDxbcIfAvailable(const std::vector<uint8_t>& dxbc) {
  HMODULE mod = LoadLibraryA("d3dcompiler_47.dll");
  if (!mod) {
    return {};
  }
  using D3DDisassembleFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, UINT, LPCSTR, ID3DBlob**);
  auto fn = reinterpret_cast<D3DDisassembleFn>(GetProcAddress(mod, "D3DDisassemble"));
  if (!fn) {
    FreeLibrary(mod);
    return {};
  }
  ID3DBlob* blob = nullptr;
  HRESULT hr = fn(dxbc.data(), dxbc.size(), 0, nullptr, &blob);
  REQUIRE(SUCCEEDED(hr));
  REQUIRE(blob != nullptr);
  std::string text(static_cast<const char*>(blob->GetBufferPointer()), blob->GetBufferSize());
  blob->Release();
  FreeLibrary(mod);
  return text;
}
#endif

}  // namespace

TEST_CASE("DXBC translator emits vertex-position sanitization and CF iteration guard",
          "[graphics][dxbc]") {
  const bool orig_sanitize = REXCVAR_GET(gpu_sanitize_vertex_position);
  const int32_t orig_cf_max = REXCVAR_GET(gpu_shader_max_cf_iterations);
  const double orig_mag = REXCVAR_GET(gpu_vertex_position_magnitude_limit);
  const double orig_min_w = REXCVAR_GET(gpu_vertex_position_min_abs_w);

  // 1. Both sanitization and CF guard disabled -> baseline minimal shader.
  REXCVAR_SET(gpu_sanitize_vertex_position, false);
  REXCVAR_SET(gpu_shader_max_cf_iterations, 0);
  const auto baseline_dxbc = TranslateMinimalVertexShader();
  REQUIRE(baseline_dxbc.size() >= 32);
  CHECK(std::memcmp(baseline_dxbc.data(), "DXBC", 4) == 0);
  CHECK_FALSE(ContainsDword(baseline_dxbc, 0x7F800000u));
  CHECK_FALSE(ContainsDword(baseline_dxbc, 100000u));

  // 2. Both enabled (default shipping parity with SPIR-V).
  REXCVAR_SET(gpu_sanitize_vertex_position, true);
  REXCVAR_SET(gpu_shader_max_cf_iterations, 100000);
  REXCVAR_SET(gpu_vertex_position_magnitude_limit, 1000000.0);
  REXCVAR_SET(gpu_vertex_position_min_abs_w, 0.0001);
  const auto guarded_dxbc = TranslateMinimalVertexShader();
  REQUIRE(guarded_dxbc.size() > baseline_dxbc.size());
  CHECK(std::memcmp(guarded_dxbc.data(), "DXBC", 4) == 0);
  // NaN/Inf exponent mask 0x7F800000 and CF budget 100000 must appear in emitted DXBC.
  CHECK(ContainsDword(guarded_dxbc, 0x7F800000u));
  CHECK(ContainsDword(guarded_dxbc, 100000u));
  CHECK(ContainsDword(guarded_dxbc, std::bit_cast<uint32_t>(2.0f)));

#if defined(_WIN32)
  // On Windows, verify d3dcompiler_47 accepts and disassembles our emitted DXBC cleanly.
  const std::string asm_text = DisassembleDxbcIfAvailable(guarded_dxbc);
  if (!asm_text.empty()) {
    CHECK(asm_text.find("0x7f800000") != std::string::npos);
    CHECK(asm_text.find("ieq") != std::string::npos);
    CHECK(asm_text.find("movc") != std::string::npos);
    CHECK(asm_text.find("uge") != std::string::npos);
  }
#endif

  // Restore CVars.
  REXCVAR_SET(gpu_sanitize_vertex_position, orig_sanitize);
  REXCVAR_SET(gpu_shader_max_cf_iterations, orig_cf_max);
  REXCVAR_SET(gpu_vertex_position_magnitude_limit, orig_mag);
  REXCVAR_SET(gpu_vertex_position_min_abs_w, orig_min_w);
}
#endif  // REX_HAS_D3D11 || REX_HAS_D3D12

TEST_CASE("Renderer parity CVar defaults match shipping expectations", "[graphics][dxbc]") {
#if REX_HAS_VULKAN
  // Vulkan standalone native resource paths must default to true.
  CHECK(REXCVAR_GET(native_vertex_buffers) == true);
  CHECK(REXCVAR_GET(native_index_buffers) == true);
  CHECK(REXCVAR_GET(native_texture_uploads) == true);
  CHECK(REXCVAR_GET(native_resolve_buffers) == true);
#endif

#if REX_HAS_D3D12
  // D3D12 parity flags.
  CHECK(REXCVAR_GET(d3d12_async_skip_incomplete_frames) == true);
  CHECK(REXCVAR_GET(d3d12_force_422_rgba8_fallback) == false);
#endif
}
