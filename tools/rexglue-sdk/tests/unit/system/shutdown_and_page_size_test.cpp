/**
 * @file        tests/unit/system/shutdown_and_page_size_test.cpp
 * @brief       Regression tests for deterministic shutdown ordering (Audio, XMA,
 *              GraphicsSystem/CommandProcessor) and 16 KiB / 64 KiB host-page
 *              emulation in BaseHeap.
 */

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>

#include <rex/audio/audio_driver.h>
#include <rex/audio/audio_system.h>
#include <rex/audio/xma/decoder.h>
#include <rex/graphics/command_processor.h>
#include <rex/graphics/graphics_system.h>
#include <rex/graphics/xenos.h>
#include <rex/memory/utils.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xtypes.h>

using rex::X_STATUS;

namespace {

class NullAudioDriver final : public rex::audio::AudioDriver {
 public:
  NullAudioDriver(rex::memory::Memory* memory, rex::thread::Semaphore* /*semaphore*/)
      : rex::audio::AudioDriver(memory) {}
  void SubmitFrame(uint32_t /*samples_ptr*/) override {}
};

class TestAudioSystem final : public rex::audio::AudioSystem {
 public:
  explicit TestAudioSystem(rex::runtime::FunctionDispatcher* dispatcher)
      : rex::audio::AudioSystem(dispatcher) {}

 protected:
  X_STATUS CreateDriver(size_t /*index*/, rex::thread::Semaphore* semaphore,
                        rex::audio::AudioDriver** out_driver) override {
    *out_driver = new NullAudioDriver(memory_, semaphore);
    return X_STATUS_SUCCESS;
  }
  void DestroyDriver(rex::audio::AudioDriver* driver) override { delete driver; }
};

class NullCommandProcessor final : public rex::graphics::CommandProcessor {
 public:
  NullCommandProcessor(rex::graphics::GraphicsSystem* gs, rex::system::KernelState* ks)
      : rex::graphics::CommandProcessor(gs, ks) {}

  void IssueSwap(uint32_t, uint32_t, uint32_t) override {}
  void TracePlaybackWroteMemory(uint32_t, uint32_t) override {}
  void RestoreEdramSnapshot(const void*) override {}

 protected:
  bool SetupContext() override { return true; }
  void ShutdownContext() override {}
  rex::graphics::Shader* LoadShader(rex::graphics::xenos::ShaderType, uint32_t, const uint32_t*,
                                    uint32_t) override {
    return nullptr;
  }
  bool IssueDraw(rex::graphics::xenos::PrimitiveType, uint32_t, IndexBufferInfo*, bool) override {
    return true;
  }
  bool IssueCopy() override { return true; }
};

class NullGraphicsProvider final : public rex::ui::GraphicsProvider {
 public:
  std::unique_ptr<rex::ui::Presenter> CreatePresenter(
      rex::ui::Presenter::HostGpuLossCallback) override {
    return nullptr;
  }
  std::unique_ptr<rex::ui::ImmediateDrawer> CreateImmediateDrawer() override { return nullptr; }
};

class NullGraphicsSystem final : public rex::graphics::GraphicsSystem {
 public:
  NullGraphicsSystem() = default;
  std::string name() const override { return "NullTestGraphics"; }

 protected:
  void CreateProvider(bool /*with_presentation*/) override {
    provider_ = std::make_unique<NullGraphicsProvider>();
  }
  std::unique_ptr<rex::graphics::CommandProcessor> CreateCommandProcessor() override {
    return std::make_unique<NullCommandProcessor>(this, kernel_state_);
  }
};

struct RuntimeFixture {
  std::unique_ptr<rex::Runtime> runtime;

  RuntimeFixture() {
    runtime = std::make_unique<rex::Runtime>(".");
    rex::RuntimeConfig config{};
    config.tool_mode = true;
    REQUIRE(runtime->Setup(std::move(config)) == X_STATUS_SUCCESS);
  }

  ~RuntimeFixture() { runtime.reset(); }
};

}  // namespace

TEST_CASE("XmaDecoder Pause and Shutdown never deadlock or hit 2s abandon", "[shutdown]") {
  RuntimeFixture fx;
  auto* dispatcher = fx.runtime->function_dispatcher();
  auto* kernel = fx.runtime->kernel_state();

  for (int i = 0; i < 10; ++i) {
    auto decoder = std::make_unique<rex::audio::XmaDecoder>(dispatcher);
    REQUIRE(decoder->Setup(kernel) == X_STATUS_SUCCESS);

    if (i % 2 == 0) {
      decoder->Pause();
    }

    auto start = std::chrono::steady_clock::now();
    decoder->Shutdown();
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - start)
                          .count();
    REQUIRE(elapsed_ms < 1000);

    // Pausing after Shutdown must be a safe no-op and never block on pause_fence_.
    decoder->Pause();
  }
}

TEST_CASE("AudioSystem wakes immediately from idle wait and paused shutdown", "[shutdown]") {
  RuntimeFixture fx;
  auto* dispatcher = fx.runtime->function_dispatcher();
  auto* kernel = fx.runtime->kernel_state();

  for (int i = 0; i < 5; ++i) {
    auto audio = std::make_unique<TestAudioSystem>(dispatcher);
    REQUIRE(audio->Setup(kernel) == X_STATUS_SUCCESS);
    // Give WorkerThreadMain a moment to enter WaitAny / idle wait.
    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    if (i % 2 == 0) {
      audio->Pause();
    }

    auto start = std::chrono::steady_clock::now();
    audio->Shutdown();
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - start)
                          .count();
    // Previously idle Sleep(500ms) or a paused shutdown race could stall for
    // 500ms-2000ms. Cooperative shutdown must complete well under 400ms.
    REQUIRE(elapsed_ms < 400);
  }
}

TEST_CASE("GraphicsSystem StopGuestCallbacks unblocks fast-yield WAIT_REG_MEM and paused CP",
          "[shutdown]") {
  RuntimeFixture fx;
  auto* dispatcher = fx.runtime->function_dispatcher();
  auto* kernel = fx.runtime->kernel_state();
  auto* mem = fx.runtime->memory();

  SECTION("PM4_WAIT_REG_MEM with wait < 0x100 exits immediately on StopGuestCallbacks") {
    auto gs = std::make_unique<NullGraphicsSystem>();
    REQUIRE(gs->SetupGuestGpu(dispatcher, kernel) == X_STATUS_SUCCESS);

    // Allocate a 4 KiB physical ring buffer and a 4-byte watched memory word.
    const uint32_t ring_guest = mem->SystemHeapAlloc(4096, 4096, rex::memory::kSystemHeapPhysical);
    const uint32_t watch_guest = mem->SystemHeapAlloc(64, 64, rex::memory::kSystemHeapPhysical);
    REQUIRE(ring_guest != 0);
    REQUIRE(watch_guest != 0);
    const uint32_t ring_phys = mem->GetPhysicalAddress(ring_guest);
    const uint32_t watch_phys = mem->GetPhysicalAddress(watch_guest);
    rex::memory::store_and_swap<uint32_t>(mem->TranslatePhysical(watch_phys), 0u);

    // Build a Type-3 PM4_WAIT_REG_MEM packet (5 payload dwords, count = 4):
    //   wait_info = 0x13 (memory space bit 4 = 1, function 3 = Equal)
    //   poll_reg_addr = watch_phys | 0x0 (endianness = none)
    //   ref = 0x12345678 (never written)
    //   mask = 0xFFFFFFFF
    //   wait = 0x10 (< 0x100: fast-yield path that previously ignored worker_running_)
    uint32_t* ring = reinterpret_cast<uint32_t*>(mem->TranslatePhysical(ring_phys));
    const uint32_t header = (3u << 30) | (4u << 16) | (rex::graphics::xenos::PM4_WAIT_REG_MEM << 8);
    rex::memory::store_and_swap<uint32_t>(&ring[0], header);
    rex::memory::store_and_swap<uint32_t>(&ring[1], 0x13u);
    rex::memory::store_and_swap<uint32_t>(&ring[2], watch_phys);
    rex::memory::store_and_swap<uint32_t>(&ring[3], 0x12345678u);
    rex::memory::store_and_swap<uint32_t>(&ring[4], 0xFFFFFFFFu);
    rex::memory::store_and_swap<uint32_t>(&ring[5], 0x10u);

    // size_log2 = 9 -> 2^(9+1) = 1024 dwords = 4096 bytes.
    gs->InitializeRingBuffer(ring_phys, 9);
    gs->command_processor()->UpdateWritePointer(6);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    auto start = std::chrono::steady_clock::now();
    gs->StopGuestCallbacks();
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - start)
                          .count();
    REQUIRE(elapsed_ms < 500);

    // Idempotent full Shutdown after StopGuestCallbacks.
    gs->Shutdown();
    mem->SystemHeapFree(watch_guest);
    mem->SystemHeapFree(ring_guest);
  }

  SECTION("Paused CommandProcessor resumes and exits cleanly on StopGuestCallbacks/Shutdown") {
    auto gs = std::make_unique<NullGraphicsSystem>();
    REQUIRE(gs->SetupGuestGpu(dispatcher, kernel) == X_STATUS_SUCCESS);
    gs->Pause();
    REQUIRE(gs->is_paused());
    REQUIRE(gs->command_processor()->is_paused());

    auto start = std::chrono::steady_clock::now();
    gs->StopGuestCallbacks();
    gs->Shutdown();
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - start)
                          .count();
    REQUIRE(elapsed_ms < 500);
  }
}

TEST_CASE("BaseHeap 16 KiB and 64 KiB host page span and protection union math", "[shutdown]") {
  using rex::memory::BaseHeap;
  using rex::memory::PageAccess;

  // 4 KiB guest page 1 (offset 0x1000..0x2000) inside a 16 KiB host page ->
  // host span [0x0000, 0x4000), covering guest pages 0..3.
  auto span16 = BaseHeap::ComputeHostPageSpan(/*start_page_number=*/1, /*page_count=*/1,
                                              /*guest_page_shift=*/12, /*host_address_offset=*/0,
                                              /*total_guest_pages=*/1024, /*host_page_size=*/16384);
  REQUIRE(span16.host_offset_start == 0x0000u);
  REQUIRE(span16.host_offset_end == 0x4000u);
  REQUIRE(span16.first_guest_page == 0u);
  REQUIRE(span16.last_guest_page == 3u);

  // Physical 0xE0000000 heap with +0x1000 host_address_offset on 16 KiB host:
  // Guest page 0 sits at host bytes [0x1000, 0x2000) -> host page [0x0000, 0x4000)
  // covering guest pages 0..2 (guest page 3 starts at host 0x4000!).
  auto span_e000 =
      BaseHeap::ComputeHostPageSpan(/*start_page_number=*/0, /*page_count=*/1,
                                    /*guest_page_shift=*/12, /*host_address_offset=*/0x1000,
                                    /*total_guest_pages=*/1024, /*host_page_size=*/16384);
  REQUIRE(span_e000.host_offset_start == 0x0000u);
  REQUIRE(span_e000.host_offset_end == 0x4000u);
  REQUIRE(span_e000.first_guest_page == 0u);
  REQUIRE(span_e000.last_guest_page == 2u);

  // Guest page 3 with +0x1000 host_address_offset starts cleanly at host 0x4000!
  auto span_e000_p3 =
      BaseHeap::ComputeHostPageSpan(/*start_page_number=*/3, /*page_count=*/1,
                                    /*guest_page_shift=*/12, /*host_address_offset=*/0x1000,
                                    /*total_guest_pages=*/1024, /*host_page_size=*/16384);
  REQUIRE(span_e000_p3.host_offset_start == 0x4000u);
  REQUIRE(span_e000_p3.host_offset_end == 0x8000u);
  REQUIRE(span_e000_p3.first_guest_page == 3u);
  REQUIRE(span_e000_p3.last_guest_page == 6u);

  // Permissive protection union preserves neighbor access.
  REQUIRE(BaseHeap::MergeGuestProtects(rex::memory::kMemoryProtectNoAccess) ==
          PageAccess::kNoAccess);
  REQUIRE(BaseHeap::MergeGuestProtects(rex::memory::kMemoryProtectRead) == PageAccess::kReadOnly);
  REQUIRE(BaseHeap::MergeGuestProtects(rex::memory::kMemoryProtectRead |
                                       rex::memory::kMemoryProtectWrite) == PageAccess::kReadWrite);
  REQUIRE(BaseHeap::MergeGuestProtects(rex::memory::kMemoryProtectWriteCombine) ==
          PageAccess::kReadWrite);
}

TEST_CASE("Memory::LockAllHeaps serializes concurrent SystemHeapAlloc/Free cleanly",
          "[shutdown][memory]") {
  rex::memory::Memory memory;
  REQUIRE(memory.Initialize());

  std::atomic<bool> started{false};
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> ops{0};
  std::thread worker([&]() {
    started.store(true, std::memory_order_release);
    while (!stop.load(std::memory_order_relaxed)) {
      uint32_t ptr = memory.SystemHeapAlloc(4096);
      if (ptr) {
        memory.SystemHeapFree(ptr);
        ops.fetch_add(1, std::memory_order_relaxed);
      }
    }
  });

  // Wait for worker to actually start allocating before interleaving LockAllHeaps().
  while (!started.load(std::memory_order_acquire) || ops.load(std::memory_order_relaxed) == 0) {
    std::this_thread::yield();
  }

  // Repeatedly acquire all heap locks while the worker allocates/frees, verifying
  // no lock-order inversion and that SystemHeapFree still works after release.
  for (int i = 0; i < 64; ++i) {
    auto guard = memory.LockAllHeaps();
    std::this_thread::yield();
  }
  stop.store(true, std::memory_order_relaxed);
  worker.join();

  CHECK(ops.load() > 0);
  uint32_t post_ptr = memory.SystemHeapAlloc(4096);
  REQUIRE(post_ptr != 0);
  memory.SystemHeapFree(post_ptr);
}
