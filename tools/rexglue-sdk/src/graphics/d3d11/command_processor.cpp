#include <rex/graphics/d3d11/command_processor.h>

#include <rex/cvar.h>
#include <rex/graphics/d3d11/graphics_system.h>
#include <rex/graphics/d3d11/profile.h>
#include <rex/graphics/util/register_write.h>
#include <rex/logging.h>
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/memory/utils.h>
#include <rex/ui/d3d11/d3d11_presenter.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

REXCVAR_DECLARE(bool, occlusion_query_enable);
REXCVAR_DECLARE(int32_t, query_occlusion_fake_sample_count);

REXCVAR_DEFINE_INT32(d3d11_buffer_cache_mb, 32, "GPU/D3D11",
                     "Retained vertex and index buffer budget in MiB, including CPU snapshots "
                     "(1-128, allocated only as needed)");
REXCVAR_DEFINE_BOOL(d3d11_constant_buffer_ranges, true, "GPU/D3D11",
                    "Append constant uploads into bounded buffers when the driver supports it");

REXCVAR_DECLARE(int32_t, gpu_wait_stats);
REXCVAR_DECLARE(bool, native_2x_msaa);
REXCVAR_DECLARE(bool, native_stencil_value_output);
REXCVAR_DECLARE(bool, native_stencil_value_output_d3d12_intel);
REXCVAR_DECLARE(bool, depth_float24_convert_in_pixel_shader);
REXCVAR_DECLARE(bool, depth_float24_round);

namespace rex::graphics::d3d11 {
D3D11CommandProcessor::D3D11CommandProcessor(D3D11GraphicsSystem* graphics,
                                             system::KernelState* kernel)
    : CommandProcessor(graphics, kernel) {}
ui::d3d11::D3D11Device& D3D11CommandProcessor::Device() const {
  return static_cast<ui::d3d11::D3D11Provider*>(graphics_system_->provider())->device();
}
bool D3D11CommandProcessor::Fail(std::string error) {
  if (failure_.empty()) {
    failure_ = std::move(error);
    REXGPU_ERROR("Native DX11 rendering stopped: {}", failure_);
  }
  return false;
}
bool D3D11CommandProcessor::SetupContext() {
  std::lock_guard lock(Device().context_mutex());
  if (!CommandProcessor::SetupContext())
    return false;
  native_gpu_diagnostics_.Initialize("d3d11");
  native_gpu_diagnostics_.BindRegisterFile(register_file_);
  uint32_t scale_x, scale_y;
  TextureCache::GetConfigDrawResolutionScale(scale_x, scale_y);
  resolution_scale_x_ = std::max(uint32_t(1), scale_x);
  resolution_scale_y_ = std::max(uint32_t(1), scale_y);
  D3D11_QUERY_DESC occlusion_desc = {};
  occlusion_desc.Query = D3D11_QUERY_OCCLUSION;
  occlusion_query_available_ =
      SUCCEEDED(Device().device()->CreateQuery(&occlusion_desc, occlusion_query_.GetAddressOf()));
  if (!occlusion_query_available_) {
    REXGPU_WARN(
        "D3D11CommandProcessor: Failed to create D3D11_QUERY_OCCLUSION, falling back to fake "
        "sample counts");
  }
  active_occlusion_query_valid_ = false;
  active_occlusion_query_addr_ = 0;
  D3D11_QUERY_DESC viz_desc = {};
  viz_desc.Query = D3D11_QUERY_OCCLUSION_PREDICATE;
  viz_query_available_ =
      SUCCEEDED(Device().device()->CreateQuery(&viz_desc, viz_query_.GetAddressOf()));
  active_viz_query_valid_ = false;
  active_viz_query_id_ = 0;
  draws_ = std::make_unique<DrawContext>(Device());
  shared_memory_ = std::make_unique<D3D11SharedMemory>(Device(), *draws_, *memory_, trace_writer_);
  shared_memory_->SetNativeDiagnostics(&native_gpu_diagnostics_);
  std::string error;
  if (!shared_memory_->Initialize(error))
    return Fail(error);
  targets_ = std::make_unique<D3D11RenderTargetCache>(*register_file_, *memory_, &trace_writer_,
                                                      Device(), *draws_, scale_x, scale_y);
  targets_->SetSharedMemory(shared_memory_.get());
  // The same options as the Direct3D 12 and Vulkan host render targets, except
  // that gamma targets always use the 16-bit storage qualified for DX11.
  D3D11RenderTargetCache::Options target_options;
  target_options.native_2x_msaa = REXCVAR_GET(native_2x_msaa);
  // The cache also requires pixel shader stencil reference support. Intel
  // drivers have mishandled this output on Direct3D 12.
  target_options.stencil_reference_output = REXCVAR_GET(native_stencil_value_output) &&
                                            (REXCVAR_GET(native_stencil_value_output_d3d12_intel) ||
                                             Device().features().vendor_id != 0x8086);
  target_options.depth_float24_convert_in_pixel_shader =
      REXCVAR_GET(depth_float24_convert_in_pixel_shader);
  target_options.depth_float24_round = REXCVAR_GET(depth_float24_round);
  if (!targets_->Initialize(target_options))
    return Fail(targets_->last_error());
  textures_ = std::make_unique<D3D11TextureCache>(*register_file_, *shared_memory_, Device(),
                                                  *draws_, scale_x, scale_y);
  primitives_ = std::make_unique<D3D11PrimitiveProcessor>(*register_file_, *memory_, trace_writer_,
                                                          *shared_memory_, Device());
  if (!primitives_->Initialize())
    return Fail("Unable to initialize native primitives");
  PipelineCache::Options options;
  options.resolution_scale_x = scale_x;
  options.resolution_scale_y = scale_y;
  options.msaa_2x_supported = targets_->msaa_2x_supported();
  options.depth_float24_convert_in_pixel_shader = targets_->depth_float24_convert_in_pixel_shader();
  options.depth_float24_round = targets_->depth_float24_round();
  pipelines_ = std::make_unique<PipelineCache>(Device(), *register_file_, options);
  guest_draw_ = std::make_unique<GuestDraw>(
      *register_file_, Device(), *draws_, *shared_memory_, *textures_, *targets_, *primitives_,
      *pipelines_, uint64_t(std::clamp(REXCVAR_GET(d3d11_buffer_cache_mb), 1, 128)) << 20,
      REXCVAR_GET(d3d11_constant_buffer_ranges));
  output_ = std::make_unique<ui::d3d11::D3D11ImageRenderer>(Device());
  if (!output_->Initialize(error))
    return Fail(error);
  gamma_buffers_ = std::make_unique<BufferCache>(Device(), 65536);
  gpu_profiler_ = std::make_unique<GpuProfiler>(Device());
  g_gpu_profiler = gpu_profiler_.get();
  SetProfileEnabled(REXCVAR_GET(gpu_wait_stats) > 0);
  textures_->BeginFrame();
  return true;
}
void D3D11CommandProcessor::ShutdownContext() {
  std::lock_guard lock(Device().context_mutex());
  CancelActiveOcclusionQueryLocked();
  occlusion_query_.Reset();
  occlusion_query_available_ = false;
  viz_query_.Reset();
  viz_query_available_ = false;
  Device().context()->ClearState();
  Device().WaitForCompletion();
  g_gpu_profiler = nullptr;
  gpu_profiler_.reset();
  guest_draw_.reset();
  output_.reset();
  fxaa_write_.Reset();
  fxaa_read_.Reset();
  fxaa_image_.Reset();
  gamma_buffers_.reset();
  active_vertex_shader_ = active_pixel_shader_ = nullptr;
  pipelines_.reset();
  primitives_.reset();
  textures_.reset();
  targets_.reset();
  if (shared_memory_)
    shared_memory_->Shutdown();
  shared_memory_.reset();
  draws_.reset();
  native_gpu_diagnostics_.WriteReport(true);
  CommandProcessor::ShutdownContext();
}
void D3D11CommandProcessor::ClearCaches() {
  std::lock_guard lock(Device().context_mutex());
  if (!draws_)
    return;
  auto save_shader = [](const Shader* shader) {
    std::vector<uint32_t> words;
    if (shader) {
      words = shader->ucode_data();
      if constexpr (std::endian::native != std::endian::big)
        for (uint32_t& word : words)
          word = std::byteswap(word);
    }
    return words;
  };
  auto vertex_code = save_shader(active_vertex_shader_);
  auto pixel_code = save_shader(active_pixel_shader_);
  draws_->Clear();
  guest_draw_->ClearCache();
  primitives_->ClearCache();
  textures_->ClearCache();
  targets_->ClearCache();
  active_vertex_shader_ = active_pixel_shader_ = nullptr;
  pipelines_->Clear();
  if (!vertex_code.empty())
    active_vertex_shader_ = pipelines_->LoadShader(xenos::ShaderType::kVertex, vertex_code);
  if (!pixel_code.empty())
    active_pixel_shader_ = pipelines_->LoadShader(xenos::ShaderType::kPixel, pixel_code);
  shared_memory_->ClearCache();
  gamma_buffers_->Clear();
  CommandProcessor::ClearCaches();
}
void D3D11CommandProcessor::InvalidateGpuMemory() {
  std::lock_guard lock(Device().context_mutex());
  if (shared_memory_) {
    shared_memory_->ClearCache();
    shared_memory_->InvalidateAllPages();
  }
}
void D3D11CommandProcessor::WriteRegister(uint32_t index, uint32_t value) {
  if (index >= XE_GPU_REG_SHADER_CONSTANT_000_X &&
      index <= XE_GPU_REG_SHADER_CONSTANT_LOOP_31 && (*register_file_)[index] == value) {
    return;
  }
  CommandProcessor::WriteRegister(index, value);
  if (textures_ && index >= XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 &&
      index <= XE_GPU_REG_SHADER_CONSTANT_FETCH_31_5)
    textures_->TextureFetchConstantWritten((index - XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0) / 6);
}
void D3D11CommandProcessor::WriteRegistersFromMem(uint32_t start_index, uint32_t* base,
                                                  uint32_t num_registers) {
  if (!num_registers)
    return;
  uint32_t end_index = start_index + num_registers - 1;
  // Constants and context registers have no write side effects in the base
  // WriteRegister, whose special cases are all below 0x2000. Guest draws read
  // the register file directly, so a range is a plain copy, as on Vulkan.
  // Texture bindings are told about changed fetch constants.
  constexpr uint32_t kFirstContextRegister = 0x2000;
  if (start_index < kFirstContextRegister || end_index > XE_GPU_REG_SHADER_CONSTANT_LOOP_31) {
    CommandProcessor::WriteRegistersFromMem(start_index, base, num_registers);
    return;
  }
  if (start_index >= XE_GPU_REG_SHADER_CONSTANT_000_X) {
    if (!draw_util::CopyAndSwapRegisters(register_file_->values + start_index, base, num_registers))
      return;
  } else {
    memory::copy_and_swap(register_file_->values + start_index, base, num_registers);
  }
  if (textures_ && start_index <= XE_GPU_REG_SHADER_CONSTANT_FETCH_31_5 &&
      end_index >= XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0) {
    uint32_t first = std::max(start_index, uint32_t(XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0));
    uint32_t last = std::min(end_index, uint32_t(XE_GPU_REG_SHADER_CONSTANT_FETCH_31_5));
    textures_->TextureFetchConstantsWritten((first - XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0) / 6,
                                            (last - XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0) / 6);
  }
}
Shader* D3D11CommandProcessor::LoadShader(xenos::ShaderType type, uint32_t address,
                                          const uint32_t* words, uint32_t count) {
  if (!pipelines_ || !failure_.empty())
    return nullptr;
  return pipelines_->LoadShader(type, {words, count});
}
bool D3D11CommandProcessor::IssueDraw(xenos::PrimitiveType type, uint32_t count,
                                      IndexBufferInfo* indices, bool explicit_mode) {
  if (!failure_.empty())
    return false;
  if (register_file_->Get<reg::RB_MODECONTROL>().edram_mode == xenos::EdramMode::kCopy)
    return IssueCopy();
  ProfileClock clock;
  // The draw context detects use of the shared context by other threads, and
  // work on this thread that changes bindings invalidates it explicitly.
  std::lock_guard lock(Device().context_mutex());
  g_profile.draws.fetch_add(1, std::memory_order_relaxed);
  GpuSwitch(GpuCategory::kDraws);
  clock.Mark(ProfilePhase::kDrawContext);
  std::string error;
  return guest_draw_->Submit(static_cast<D3D11Shader*>(active_vertex_shader_),
                             static_cast<D3D11Shader*>(active_pixel_shader_), error,
                             IsReadbackMemexportEnabled(true)) ||
         Fail(error);
}
bool D3D11CommandProcessor::IssueCopy() {
  NativeGpuDiagnostics::RouteScope route(&native_gpu_diagnostics_,
                                         NativeGpuDiagnostics::RouteSystem::kResolves);
  route.Native();
  if (!failure_.empty())
    return false;
  std::lock_guard lock(Device().context_mutex());
  ProfileClock clock;
  draws_->Invalidate();
  g_profile.resolves.fetch_add(1, std::memory_order_relaxed);
  GpuSwitch(GpuCategory::kResolves);
  uint32_t address, length;
  bool resolved =
      targets_->Resolve(*shared_memory_, *textures_, *memory_, trace_writer_, address, length);
  clock.Mark(ProfilePhase::kResolve);
  route.Finish(resolved);
  return resolved || Fail(targets_->last_error());
}
void D3D11CommandProcessor::OnPrimaryBufferEnd() {
  std::lock_guard lock(Device().context_mutex());
  Device().context()->Flush();
}
void D3D11CommandProcessor::TracePlaybackWroteMemory(uint32_t address, uint32_t length) {
  if (!shared_memory_)
    return;
  shared_memory_->MemoryInvalidationCallback(address, length, true);
  primitives_->MemoryInvalidationCallback(address, length, true);
}
void D3D11CommandProcessor::RestoreEdramSnapshot(const void* snapshot) {
  if (!failure_.empty() || !targets_)
    return;
  std::lock_guard lock(Device().context_mutex());
  if (!targets_->RestoreEdramSnapshot(snapshot))
    Fail(targets_->last_error());
}
void D3D11CommandProcessor::IssueSwap(uint32_t pointer, uint32_t width, uint32_t height) {
  NativeGpuDiagnostics::RouteScope route(&native_gpu_diagnostics_,
                                         NativeGpuDiagnostics::RouteSystem::kHostPresentation);
  route.Native();
  if (!failure_.empty() || !graphics_system_->presenter())
    return;
  ProfileClock clock;
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> source, gamma;
  std::shared_ptr<const BufferVersion> gamma_version;
  xenos::TextureFormat format;
  uint32_t swizzle, source_width, source_height, gamma_mode;
  bool scaled;
  std::string error;
  {
    std::lock_guard lock(Device().context_mutex());
    CancelActiveOcclusionQueryLocked();
    draws_->Invalidate();
    GpuSwitch(GpuCategory::kSwap);
    source = textures_->RequestSwapTexture(format, swizzle, source_width, source_height, scaled);
    if (!source) {
      Fail(textures_->last_error());
      return;
    }
    width =
        width ? std::min(width * (scaled ? textures_->draw_resolution_scale_x() : 1), source_width)
              : source_width;
    height = height ? std::min(height * (scaled ? textures_->draw_resolution_scale_y() : 1),
                               source_height)
                    : source_height;
    gamma_mode = (format == xenos::TextureFormat::k_2_10_10_10 ||
                  format == xenos::TextureFormat::k_2_10_10_10_AS_16_16_16_16)
                     ? 2
                     : 1;
    auto* data = gamma_mode == 2 ? reinterpret_cast<const uint8_t*>(gamma_ramp_pwl_rgb())
                                 : reinterpret_cast<const uint8_t*>(gamma_ramp_256_entry_table());
    gamma_version = gamma_buffers_->GetOrCreate({data, gamma_mode == 2 ? 128 * 3 * 4u : 256 * 4u},
                                                BufferKind::kRaw, error);
    if (!gamma_version) {
      Fail(error);
      return;
    }
    gamma = gamma_version->raw_view();
  }
  // The presenter owns mailbox publication. Never take its producer/consumer
  // lock while already holding the device lock: UI painting uses that order.
  system::X_VIDEO_MODE video_mode;
  kernel::xboxkrnl::VdQueryVideoMode(&video_mode);
  uint32_t display_width = std::max(1u, uint32_t(video_mode.display_width));
  uint32_t display_height = std::max(1u, uint32_t(video_mode.display_height));
  bool refreshed = graphics_system_->presenter()->RefreshGuestOutput(
      width, height, display_width, display_height,
      [&](ui::Presenter::GuestOutputRefreshContext& base) {
        std::lock_guard lock(Device().context_mutex());
        auto& context = static_cast<ui::d3d11::D3D11Presenter::RefreshContext&>(base);
        auto effect = GetActualSwapPostEffect();
        bool fxaa = effect == SwapPostEffect::kFxaa || effect == SwapPostEffect::kFxaaExtreme;
        context.SetIs8bpc(gamma_mode == 1 && !fxaa);
        draws_->Invalidate();
        if (fxaa && !PrepareFxaaImage(width, height, error))
          return false;
        if (!output_->Draw(source.Get(), fxaa ? fxaa_write_.Get() : context.render_target(), width,
                           height, {0, 0, width, height}, swizzle, gamma_mode, gamma.Get(), error,
                           fxaa))
          return false;
        return !fxaa || output_->ApplyFxaa(fxaa_read_.Get(), context.unordered_access(), width,
                                           height, effect == SwapPostEffect::kFxaaExtreme, error);
      });
  if (!refreshed && !error.empty()) {
    Fail(error);
    return;
  }
  {
    std::lock_guard lock(Device().context_mutex());
    CancelActiveOcclusionQueryLocked();
    draws_->Invalidate();
    primitives_->EndFrame();
    shared_memory_->OnGuestFrameEnd();
    native_gpu_diagnostics_.Frame();
    textures_->BeginFrame();
    gpu_profiler_->EndFrame();
    SetProfileEnabled(REXCVAR_GET(gpu_wait_stats) > 0);
    Device().context()->Flush();
  }
  clock.Mark(ProfilePhase::kSwap);
  route.Finish(refreshed);
}

bool D3D11CommandProcessor::PrepareFxaaImage(uint32_t width, uint32_t height, std::string& error) {
  if (fxaa_image_) {
    D3D11_TEXTURE2D_DESC previous;
    fxaa_image_->GetDesc(&previous);
    if (previous.Width == width && previous.Height == height)
      return true;
  }
  D3D11_TEXTURE2D_DESC description = {};
  description.Width = width;
  description.Height = height;
  description.MipLevels = description.ArraySize = description.SampleDesc.Count = 1;
  description.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
  description.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> image;
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> read;
  Microsoft::WRL::ComPtr<ID3D11RenderTargetView> write;
  HRESULT result = Device().device()->CreateTexture2D(&description, nullptr, image.GetAddressOf());
  if (SUCCEEDED(result))
    result = Device().device()->CreateShaderResourceView(image.Get(), nullptr, read.GetAddressOf());
  if (SUCCEEDED(result))
    result = Device().device()->CreateRenderTargetView(image.Get(), nullptr, write.GetAddressOf());
  if (FAILED(result)) {
    error = "Unable to create the native FXAA gamma and luma image";
    return false;
  }
  fxaa_image_ = std::move(image);
  fxaa_read_ = std::move(read);
  fxaa_write_ = std::move(write);
  return true;
}

uint64_t D3D11CommandProcessor::NormalizeOcclusionSamples(uint64_t samples, uint32_t scale_x,
                                                          uint32_t scale_y) noexcept {
  if (samples == 0) {
    return 0;
  }
  const uint64_t scale = uint64_t(std::max(uint32_t(1), scale_x)) *
                         uint64_t(std::max(uint32_t(1), scale_y));
  if (scale <= 1) {
    return samples;
  }
  return (samples + (scale >> 1)) / scale;
}

void D3D11CommandProcessor::WriteGuestOcclusionResult(
    xenos::xe_gpu_depth_sample_counts* sample_counts, uint64_t samples) noexcept {
  if (!sample_counts) {
    return;
  }
  const uint32_t clamped = samples > uint64_t(UINT32_MAX) ? UINT32_MAX : uint32_t(samples);
  sample_counts->Total_A = clamped;
  sample_counts->Total_B = 0;
  sample_counts->ZPass_A = clamped;
  sample_counts->ZPass_B = 0;
  sample_counts->ZFail_A = 0;
  sample_counts->ZFail_B = 0;
  sample_counts->StencilFail_A = 0;
  sample_counts->StencilFail_B = 0;
}

void D3D11CommandProcessor::CancelActiveOcclusionQueryLocked() {
  if (active_occlusion_query_valid_ && occlusion_query_) {
    Device().context()->End(occlusion_query_.Get());
  }
  active_occlusion_query_valid_ = false;
  active_occlusion_query_addr_ = 0;
  if (active_viz_query_valid_ && viz_query_) {
    Device().context()->End(viz_query_.Get());
  }
  active_viz_query_valid_ = false;
  active_viz_query_id_ = 0;
}

bool D3D11CommandProcessor::SupportsVisibilityQueryDraw() const {
  return REXCVAR_GET(occlusion_query_enable) && viz_query_available_ && viz_query_ != nullptr &&
         active_viz_query_valid_;
}

bool D3D11CommandProcessor::BeginVisibilityQuery(uint32_t id) {
  if (!REXCVAR_GET(occlusion_query_enable) || !viz_query_available_ || !viz_query_) {
    return false;
  }
  std::lock_guard lock(Device().context_mutex());
  ID3D11DeviceContext* ctx = Device().context();
  if (active_viz_query_valid_) {
    ctx->End(viz_query_.Get());
    active_viz_query_valid_ = false;
  }
  ctx->Begin(viz_query_.Get());
  active_viz_query_id_ = id & 0x3Fu;
  active_viz_query_valid_ = true;
  return true;
}

std::optional<bool> D3D11CommandProcessor::EndVisibilityQuery(uint32_t id) {
  if (!REXCVAR_GET(occlusion_query_enable) || !viz_query_available_ || !viz_query_) {
    return std::nullopt;
  }
  std::lock_guard lock(Device().context_mutex());
  if (!active_viz_query_valid_ || active_viz_query_id_ != (id & 0x3Fu)) {
    return std::nullopt;
  }
  ID3D11DeviceContext* ctx = Device().context();
  ctx->End(viz_query_.Get());
  active_viz_query_valid_ = false;
  active_viz_query_id_ = 0;
  ctx->Flush();

  BOOL visible = FALSE;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
  HRESULT hr = S_FALSE;
  while ((hr = ctx->GetData(viz_query_.Get(), &visible, sizeof(visible), 0)) == S_FALSE) {
    if (std::chrono::steady_clock::now() >= deadline) {
      REXGPU_WARN("D3D11CommandProcessor: Visibility query readback timed out");
      return std::nullopt;
    }
    std::this_thread::yield();
  }
  if (FAILED(hr)) {
    return std::nullopt;
  }
  return visible != FALSE;
}

void D3D11CommandProcessor::WaitForBackendIdle() {
  std::lock_guard lock(Device().context_mutex());
  Device().WaitForCompletion();
}

bool D3D11CommandProcessor::ExecutePacketType3_EVENT_WRITE_ZPD(memory::RingBuffer* reader,
                                                               uint32_t packet, uint32_t count) {
  if (!REXCVAR_GET(occlusion_query_enable) || !occlusion_query_available_ || !occlusion_query_) {
    return CommandProcessor::ExecutePacketType3_EVENT_WRITE_ZPD(reader, packet, count);
  }

  const uint32_t kQueryFinished = rex::byte_swap(0xFFFFFEEDu);
  assert_true(count == 1);
  const uint32_t initiator = reader->ReadAndSwap<uint32_t>();
  WriteRegister(XE_GPU_REG_VGT_EVENT_INITIATOR, initiator & 0x3F);

  const uint32_t sample_count_addr = register_file_->values[XE_GPU_REG_RB_SAMPLE_COUNT_ADDR];
  auto* sample_counts =
      memory_->TranslatePhysical<xenos::xe_gpu_depth_sample_counts*>(sample_count_addr);
  if (!sample_counts) {
    std::lock_guard lock(Device().context_mutex());
    CancelActiveOcclusionQueryLocked();
    return true;
  }

  auto write_fallback_result = [sample_counts]() -> bool {
    const uint32_t kFallbackFinished = rex::byte_swap(0xFFFFFEEDu);
    const auto fake_sample_count = REXCVAR_GET(query_occlusion_fake_sample_count);
    if (fake_sample_count < 0) {
      return true;
    }
    const bool is_end_via_z_pass = sample_counts->ZPass_A == kFallbackFinished &&
                                   sample_counts->ZPass_B == kFallbackFinished;
    const bool is_end_via_z_fail = sample_counts->ZFail_A == kFallbackFinished &&
                                   sample_counts->ZFail_B == kFallbackFinished;
    std::memset(sample_counts, 0, sizeof(xenos::xe_gpu_depth_sample_counts));
    if (is_end_via_z_pass || is_end_via_z_fail) {
      sample_counts->ZPass_A = fake_sample_count;
      sample_counts->Total_A = fake_sample_count;
    }
    return true;
  };

  const bool is_end_via_z_pass =
      sample_counts->ZPass_A == kQueryFinished && sample_counts->ZPass_B == kQueryFinished;
  const bool is_end_via_z_fail =
      sample_counts->ZFail_A == kQueryFinished && sample_counts->ZFail_B == kQueryFinished;
  const bool is_end = is_end_via_z_pass || is_end_via_z_fail;

  std::lock_guard lock(Device().context_mutex());
  ID3D11DeviceContext* ctx = Device().context();
  if (!is_end) {
    if (active_occlusion_query_valid_ && active_occlusion_query_addr_ != sample_count_addr) {
      CancelActiveOcclusionQueryLocked();
      return write_fallback_result();
    }
    if (!active_occlusion_query_valid_) {
      ctx->Begin(occlusion_query_.Get());
      active_occlusion_query_addr_ = sample_count_addr;
      active_occlusion_query_valid_ = true;
    }
    return true;
  }

  if (!active_occlusion_query_valid_ || active_occlusion_query_addr_ != sample_count_addr) {
    CancelActiveOcclusionQueryLocked();
    return write_fallback_result();
  }

  ctx->End(occlusion_query_.Get());
  active_occlusion_query_valid_ = false;
  active_occlusion_query_addr_ = 0;
  ctx->Flush();

  uint64_t samples = 0;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
  HRESULT hr = S_FALSE;
  while ((hr = ctx->GetData(occlusion_query_.Get(), &samples, sizeof(samples), 0)) == S_FALSE) {
    if (std::chrono::steady_clock::now() >= deadline) {
      REXGPU_WARN("D3D11CommandProcessor: Occlusion query readback timed out, falling back");
      return write_fallback_result();
    }
    std::this_thread::yield();
  }
  if (FAILED(hr)) {
    REXGPU_WARN("D3D11CommandProcessor: Occlusion query GetData failed (0x{:08X}), falling back",
                uint32_t(hr));
    return write_fallback_result();
  }

  samples = NormalizeOcclusionSamples(samples, resolution_scale_x_, resolution_scale_y_);
  WriteGuestOcclusionResult(sample_counts, samples);
  return true;
}
}  // namespace rex::graphics::d3d11
