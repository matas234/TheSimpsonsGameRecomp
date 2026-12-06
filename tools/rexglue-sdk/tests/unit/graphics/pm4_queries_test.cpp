/**
 * @file        tests/unit/graphics/pm4_queries_test.cpp
 * @brief       Unit tests for PM4_VIZ_QUERY, conditional rendering, PM4_EVENT_WRITE_EXT,
 *              PM4_WAIT_FOR_IDLE, and SourceSelect::kImmediate inline index draws.
 */

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

#include <rex/graphics/command_processor.h>
#include <rex/graphics/graphics_system.h>
#include <rex/graphics/register_file.h>
#include <rex/graphics/registers.h>
#include <rex/graphics/xenos.h>
#include <rex/memory.h>
#include <rex/memory/ring_buffer.h>
#include <rex/memory/utils.h>
#include <rex/runtime.h>
#include <rex/ui/graphics_provider.h>

namespace {

using rex::X_STATUS;
using namespace rex::graphics;
using namespace rex::graphics::xenos;

struct RecordedDraw {
  PrimitiveType prim_type = PrimitiveType::kNone;
  uint32_t index_count = 0;
  bool has_indices = false;
  uint32_t index_guest_base = 0;
  size_t index_length = 0;
  IndexFormat index_format = IndexFormat::kInt16;
  Endian index_endian = Endian::kNone;
  uint32_t color_mask_during_draw = 0;
  uint32_t depth_control_during_draw = 0;
  std::vector<uint8_t> index_bytes;
};

class QueryTestCommandProcessor final : public CommandProcessor {
 public:
  QueryTestCommandProcessor(GraphicsSystem* gs, rex::system::KernelState* ks)
      : CommandProcessor(gs, ks) {}

  bool RunPacket(const std::vector<uint32_t>& words_host_order, uint32_t ring_phys_base) {
    uint8_t* phys_ptr = memory_->TranslatePhysical(ring_phys_base);
    REQUIRE(phys_ptr != nullptr);
    const size_t byte_len = words_host_order.size() * sizeof(uint32_t);
    for (size_t i = 0; i < words_host_order.size(); ++i) {
      rex::memory::store_and_swap<uint32_t>(phys_ptr + i * sizeof(uint32_t), words_host_order[i]);
    }
    rex::memory::RingBuffer ring(phys_ptr, byte_len + 64);
    ring.AdvanceWrite(byte_len);
    bool ok = true;
    while (!ring.empty() && ok) {
      ok = ExecutePacket(&ring);
    }
    return ok;
  }

  void SetReg(uint32_t reg, uint32_t val) { WriteRegister(reg, val); }
  uint32_t GetReg(uint32_t reg) const { return register_file_->values[reg]; }
  void IssueSwap(uint32_t, uint32_t, uint32_t) override {}
  void TracePlaybackWroteMemory(uint32_t, uint32_t) override {}
  void RestoreEdramSnapshot(const void*) override {}

  std::optional<bool> next_backend_viz_result;
  bool simulate_backend_viz_support = false;
  uint32_t begin_viz_calls = 0;
  uint32_t end_viz_calls = 0;
  uint32_t wait_idle_calls = 0;
  std::vector<RecordedDraw> draws;

 protected:
  bool SetupContext() override { return true; }
  void ShutdownContext() override {}
  Shader* LoadShader(ShaderType, uint32_t, const uint32_t*, uint32_t) override { return nullptr; }
  bool IssueCopy() override { return true; }

  bool IssueDraw(PrimitiveType prim_type, uint32_t index_count, IndexBufferInfo* index_buffer_info,
                 bool /*major_mode_explicit*/) override {
    RecordedDraw d;
    d.prim_type = prim_type;
    d.index_count = index_count;
    d.color_mask_during_draw = register_file_->values[XE_GPU_REG_RB_COLOR_MASK];
    d.depth_control_during_draw = register_file_->values[XE_GPU_REG_RB_DEPTHCONTROL];
    if (index_buffer_info) {
      d.has_indices = true;
      d.index_guest_base = index_buffer_info->guest_base;
      d.index_length = index_buffer_info->length;
      d.index_format = index_buffer_info->format;
      d.index_endian = index_buffer_info->endianness;
      if (const uint8_t* p = memory_->TranslatePhysical(index_buffer_info->guest_base)) {
        d.index_bytes.assign(p, p + index_buffer_info->length);
      }
    }
    draws.push_back(std::move(d));
    return true;
  }

  bool SupportsVisibilityQueryDraw() const override { return simulate_backend_viz_support; }

  bool BeginVisibilityQuery(uint32_t /*id*/) override {
    ++begin_viz_calls;
    return simulate_backend_viz_support;
  }

  std::optional<bool> EndVisibilityQuery(uint32_t /*id*/) override {
    ++end_viz_calls;
    auto r = next_backend_viz_result;
    next_backend_viz_result.reset();
    return r;
  }

  void WaitForBackendIdle() override { ++wait_idle_calls; }
};

class QueryTestGraphicsProvider final : public rex::ui::GraphicsProvider {
 public:
  std::unique_ptr<rex::ui::Presenter> CreatePresenter(rex::ui::Presenter::HostGpuLossCallback) override {
    return nullptr;
  }
  std::unique_ptr<rex::ui::ImmediateDrawer> CreateImmediateDrawer() override { return nullptr; }
};

class QueryTestGraphicsSystem final : public GraphicsSystem {
 public:
  std::string name() const override { return "QueryTestGraphics"; }
  QueryTestCommandProcessor* test_cp() const {
    return static_cast<QueryTestCommandProcessor*>(command_processor_.get());
  }

 protected:
  void CreateProvider(bool /*with_presentation*/) override {
    provider_ = std::make_unique<QueryTestGraphicsProvider>();
  }
  std::unique_ptr<CommandProcessor> CreateCommandProcessor() override {
    return std::make_unique<QueryTestCommandProcessor>(this, kernel_state_);
  }
};

constexpr uint32_t MakeType3(Type3Opcode opcode, uint32_t payload_dwords) {
  return (3u << 30) | ((payload_dwords - 1u) << 16) | (uint32_t(opcode) << 8);
}

uint32_t MakeDrawInitiator(PrimitiveType prim, uint32_t num_indices, SourceSelect src,
                           IndexFormat fmt = IndexFormat::kInt16) {
  reg::VGT_DRAW_INITIATOR init{};
  init.prim_type = prim;
  init.source_select = src;
  init.index_size = fmt;
  init.num_indices = num_indices;
  return init.value;
}

void ConfigureDefaultDrawState(QueryTestCommandProcessor& cp, uint32_t sc_x0, uint32_t sc_y0,
                               uint32_t sc_x1, uint32_t sc_y1, float z_min = 0.0f,
                               float z_max = 1.0f) {
  reg::RB_MODECONTROL mode{};
  mode.edram_mode = EdramMode::kColorDepth;
  cp.SetReg(XE_GPU_REG_RB_MODECONTROL, mode.value);

  reg::RB_SURFACE_INFO surf{};
  surf.surface_pitch = 1280;
  cp.SetReg(XE_GPU_REG_RB_SURFACE_INFO, surf.value);

  reg::PA_SC_SCREEN_SCISSOR_TL sst{};
  sst.tl_x = 0;
  sst.tl_y = 0;
  cp.SetReg(XE_GPU_REG_PA_SC_SCREEN_SCISSOR_TL, sst.value);
  reg::PA_SC_SCREEN_SCISSOR_BR ssb{};
  ssb.br_x = 1280;
  ssb.br_y = 720;
  cp.SetReg(XE_GPU_REG_PA_SC_SCREEN_SCISSOR_BR, ssb.value);

  reg::PA_SC_WINDOW_OFFSET woff{};
  cp.SetReg(XE_GPU_REG_PA_SC_WINDOW_OFFSET, woff.value);

  reg::PA_SC_WINDOW_SCISSOR_TL wst{};
  wst.tl_x = sc_x0;
  wst.tl_y = sc_y0;
  wst.window_offset_disable = 1;
  cp.SetReg(XE_GPU_REG_PA_SC_WINDOW_SCISSOR_TL, wst.value);
  reg::PA_SC_WINDOW_SCISSOR_BR wsb{};
  wsb.br_x = sc_x1;
  wsb.br_y = sc_y1;
  cp.SetReg(XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR, wsb.value);

  reg::PA_CL_VTE_CNTL vte{};
  vte.vport_x_scale_ena = 1;
  vte.vport_x_offset_ena = 1;
  vte.vport_y_scale_ena = 1;
  vte.vport_y_offset_ena = 1;
  vte.vport_z_scale_ena = 1;
  vte.vport_z_offset_ena = 1;
  cp.SetReg(XE_GPU_REG_PA_CL_VTE_CNTL, vte.value);

  auto f32 = [](float v) { return std::bit_cast<uint32_t>(v); };
  cp.SetReg(XE_GPU_REG_PA_CL_VPORT_XSCALE, f32(640.0f));
  cp.SetReg(XE_GPU_REG_PA_CL_VPORT_XOFFSET, f32(640.0f));
  cp.SetReg(XE_GPU_REG_PA_CL_VPORT_YSCALE, f32(-360.0f));
  cp.SetReg(XE_GPU_REG_PA_CL_VPORT_YOFFSET, f32(360.0f));
  cp.SetReg(XE_GPU_REG_PA_CL_VPORT_ZSCALE, f32(z_max - z_min));
  cp.SetReg(XE_GPU_REG_PA_CL_VPORT_ZOFFSET, f32(z_min));

  cp.SetReg(XE_GPU_REG_RB_COLOR_MASK, 0x0000000Fu);
  reg::RB_DEPTHCONTROL dc{};
  dc.z_enable = 1;
  dc.z_write_enable = 1;
  dc.zfunc = CompareFunction::kLess;
  cp.SetReg(XE_GPU_REG_RB_DEPTHCONTROL, dc.value);
}

struct QueryTestFixture {
  std::unique_ptr<rex::Runtime> runtime;
  std::unique_ptr<QueryTestGraphicsSystem> gs_owner;
  QueryTestGraphicsSystem* gs = nullptr;
  QueryTestCommandProcessor* cp = nullptr;
  uint32_t scratch_phys = 0;

  QueryTestFixture() {
    runtime = std::make_unique<rex::Runtime>(".");
    gs_owner = std::make_unique<QueryTestGraphicsSystem>();
    gs = gs_owner.get();
    rex::RuntimeConfig cfg{};
    cfg.tool_mode = true;
    REQUIRE(runtime->Setup(std::move(cfg)) == X_STATUS_SUCCESS);
    REQUIRE(gs->Setup(runtime->function_dispatcher(), runtime->kernel_state(), nullptr, false) ==
            X_STATUS_SUCCESS);
    cp = gs->test_cp();
    REQUIRE(cp != nullptr);
    // Stop the background CP thread so unit tests can drive ExecutePacket synchronously.
    cp->RequestStop();
    cp->Shutdown();
    auto* heap = runtime->memory()->LookupHeapByType(true, 4096);
    REQUIRE(heap != nullptr);
    REQUIRE(heap->Alloc(0x00040000, 4096,
                        rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit,
                        rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite, false,
                        &scratch_phys));
  }

  ~QueryTestFixture() {
    if (gs) {
      gs->Shutdown();
    }
    if (runtime) {
      runtime->Shutdown();
    }
  }
};

}  // namespace

TEST_CASE("PM4_VIZ_QUERY tracks real visibility results and gates conditional draws",
          "[graphics][pm4]") {
  QueryTestFixture fx;
  auto& cp = *fx.cp;
  ConfigureDefaultDrawState(cp, 0, 0, 1280, 720);

  // 1. Empty query (no draws inside query ID 5) must CLEAR bit 5, NOT hardcode it to 1.
  cp.SetReg(XE_GPU_REG_PA_SC_VIZ_QUERY_STATUS_0, 0xFFFFFFFFu);
  REQUIRE(cp.RunPacket({MakeType3(PM4_VIZ_QUERY, 1), 5u}, fx.scratch_phys));
  REQUIRE(cp.RunPacket({MakeType3(PM4_VIZ_QUERY, 1), 0x100u | 5u}, fx.scratch_phys));
  CHECK((cp.GetReg(XE_GPU_REG_PA_SC_VIZ_QUERY_STATUS_0) & (1u << 5)) == 0u);
  CHECK(cp.begin_viz_calls == 1u);
  CHECK(cp.end_viz_calls == 1u);

  // 2. Conditional PM4_DRAW_INDX referencing invisible query ID 5 (viz_use=0x100) must be skipped.
  const uint32_t auto_draw = MakeDrawInitiator(PrimitiveType::kTriangleList, 3, SourceSelect::kAutoIndex);
  REQUIRE(cp.RunPacket({MakeType3(PM4_DRAW_INDX, 2), 0x100u | 5u, auto_draw}, fx.scratch_phys));
  CHECK(cp.draws.empty());

  // 3. Backend-backed visibility query with kill_pix_post_hi_z=1 must mask off color/depth writes
  //    during IssueDraw, restore them afterward, and write the backend's visibility verdict.
  cp.simulate_backend_viz_support = true;
  cp.next_backend_viz_result = true;

  reg::PA_SC_VIZ_QUERY vq{};
  vq.viz_query_ena = 1;
  vq.viz_query_id = 5;
  vq.kill_pix_post_hi_z = 1;
  cp.SetReg(XE_GPU_REG_PA_SC_VIZ_QUERY, vq.value);

  const uint32_t orig_color_mask = cp.GetReg(XE_GPU_REG_RB_COLOR_MASK);
  const uint32_t orig_depth_ctrl = cp.GetReg(XE_GPU_REG_RB_DEPTHCONTROL);

  REQUIRE(cp.RunPacket({MakeType3(PM4_VIZ_QUERY, 1), 5u}, fx.scratch_phys));
  REQUIRE(cp.RunPacket({MakeType3(PM4_DRAW_INDX, 2), 0u, auto_draw}, fx.scratch_phys));
  REQUIRE(cp.RunPacket({MakeType3(PM4_VIZ_QUERY, 1), 0x100u | 5u}, fx.scratch_phys));

  REQUIRE(cp.draws.size() == 1u);
  CHECK(cp.draws[0].color_mask_during_draw == 0u);
  reg::RB_DEPTHCONTROL dc_during{};
  dc_during.value = cp.draws[0].depth_control_during_draw;
  CHECK(dc_during.z_enable == 1u);
  CHECK(dc_during.z_write_enable == 0u);
  CHECK(cp.GetReg(XE_GPU_REG_RB_COLOR_MASK) == orig_color_mask);
  CHECK(cp.GetReg(XE_GPU_REG_RB_DEPTHCONTROL) == orig_depth_ctrl);
  CHECK((cp.GetReg(XE_GPU_REG_PA_SC_VIZ_QUERY_STATUS_0) & (1u << 5)) != 0u);

  // 4. Conditional draw referencing visible query ID 5 now executes!
  cp.SetReg(XE_GPU_REG_PA_SC_VIZ_QUERY, 0u);
  REQUIRE(cp.RunPacket({MakeType3(PM4_DRAW_INDX, 2), 0x100u | 5u, auto_draw}, fx.scratch_phys));
  CHECK(cp.draws.size() == 2u);

  // 5. High-word query ID 37 -> PA_SC_VIZ_QUERY_STATUS_1 bit 5, transitioning true -> false.
  cp.next_backend_viz_result = true;
  REQUIRE(cp.RunPacket({MakeType3(PM4_VIZ_QUERY, 1), 37u}, fx.scratch_phys));
  REQUIRE(cp.RunPacket({MakeType3(PM4_VIZ_QUERY, 1), 0x100u | 37u}, fx.scratch_phys));
  CHECK((cp.GetReg(XE_GPU_REG_PA_SC_VIZ_QUERY_STATUS_1) & (1u << 5)) != 0u);

  cp.next_backend_viz_result = false;
  REQUIRE(cp.RunPacket({MakeType3(PM4_VIZ_QUERY, 1), 37u}, fx.scratch_phys));
  REQUIRE(cp.RunPacket({MakeType3(PM4_VIZ_QUERY, 1), 0x100u | 37u}, fx.scratch_phys));
  CHECK((cp.GetReg(XE_GPU_REG_PA_SC_VIZ_QUERY_STATUS_1) & (1u << 5)) == 0u);
}

TEST_CASE("PM4_EVENT_WRITE_EXT reports accumulated clipped draw extents instead of 8192x8192",
          "[graphics][pm4]") {
  QueryTestFixture fx;
  auto& cp = *fx.cp;
  const uint32_t kExtPhys = fx.scratch_phys + 0x20000;
  uint8_t* ext_ptr = fx.runtime->memory()->TranslatePhysical(kExtPhys);
  REQUIRE(ext_ptr != nullptr);

  auto read_extents_be16 = [&]() -> std::array<uint16_t, 6> {
    std::array<uint16_t, 6> out{};
    rex::memory::copy_and_swap_16_unaligned(out.data(), ext_ptr, out.size());
    return out;
  };

  // 1. SCREEN_EXT_INIT with no draws -> empty [0, 0, 0, 0, 0, 0].
  REQUIRE(cp.RunPacket({MakeType3(PM4_EVENT_WRITE, 1), uint32_t(SCREEN_EXT_INIT)}, fx.scratch_phys));
  REQUIRE(cp.RunPacket({MakeType3(PM4_EVENT_WRITE_EXT, 2), uint32_t(SCREEN_EXT_RPT),
                        kExtPhys | uint32_t(Endian::k8in16)},
                       fx.scratch_phys));
  auto empty = read_extents_be16();
  CHECK(empty[0] == 0);
  CHECK(empty[1] == 0);
  CHECK(empty[2] == 0);
  CHECK(empty[3] == 0);

  // 2. Two draws with different scissor rects -> reported extent is exact union in 8x8 tiles.
  const uint32_t auto_draw = MakeDrawInitiator(PrimitiveType::kTriangleList, 3, SourceSelect::kAutoIndex);
  ConfigureDefaultDrawState(cp, 64, 128, 320, 256, 0.25f, 0.75f);
  REQUIRE(cp.RunPacket({MakeType3(PM4_DRAW_INDX_2, 1), auto_draw}, fx.scratch_phys));

  ConfigureDefaultDrawState(cp, 200, 160, 400, 304, 0.1f, 0.5f);
  REQUIRE(cp.RunPacket({MakeType3(PM4_DRAW_INDX_2, 1), auto_draw}, fx.scratch_phys));

  REQUIRE(cp.RunPacket({MakeType3(PM4_EVENT_WRITE_EXT, 2), uint32_t(SCREEN_EXT_RPT),
                        kExtPhys | uint32_t(Endian::k8in16)},
                       fx.scratch_phys));
  auto union_ext = read_extents_be16();
  CHECK(union_ext[0] == (64u >> 3));   // min_x = 8
  CHECK(union_ext[1] == (400u >> 3));  // max_x = 50
  CHECK(union_ext[2] == (128u >> 3));  // min_y = 16
  CHECK(union_ext[3] == (304u >> 3));  // max_y = 38
  CHECK(union_ext[4] < union_ext[5]);
}

TEST_CASE("PM4_WAIT_FOR_IDLE invokes backend idle sync and SourceSelect::kImmediate draws inline",
          "[graphics][pm4]") {
  QueryTestFixture fx;
  auto& cp = *fx.cp;
  ConfigureDefaultDrawState(cp, 0, 0, 1280, 720);

  // PM4_WAIT_FOR_IDLE calls WaitForBackendIdle().
  CHECK(cp.wait_idle_calls == 0u);
  REQUIRE(cp.RunPacket({MakeType3(PM4_WAIT_FOR_IDLE, 1), 0u}, fx.scratch_phys));
  CHECK(cp.wait_idle_calls == 1u);

  // SourceSelect::kImmediate (16-bit indices packed 2 per dword) succeeds and submits IndexBufferInfo.
  const uint32_t imm_init = MakeDrawInitiator(PrimitiveType::kTriangleList, 3,
                                              SourceSelect::kImmediate, IndexFormat::kInt16);
  REQUIRE(cp.RunPacket({MakeType3(PM4_DRAW_INDX_2, 3), imm_init, 0x00010002u, 0x00030000u},
                       fx.scratch_phys));
  REQUIRE(cp.draws.size() == 1u);
  CHECK(cp.draws[0].has_indices);
  CHECK(cp.draws[0].index_count == 3u);
  CHECK(cp.draws[0].index_format == IndexFormat::kInt16);
  CHECK(cp.draws[0].index_length == 6u);
  REQUIRE(cp.draws[0].index_bytes.size() == 6u);
  // Big-endian bytes in ring: 00 01 00 02 00 03.
  CHECK(cp.draws[0].index_bytes[0] == 0x00);
  CHECK(cp.draws[0].index_bytes[1] == 0x01);
  CHECK(cp.draws[0].index_bytes[2] == 0x00);
  CHECK(cp.draws[0].index_bytes[3] == 0x02);
  CHECK(cp.draws[0].index_bytes[4] == 0x00);
  CHECK(cp.draws[0].index_bytes[5] == 0x03);
}
