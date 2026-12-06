// Differential & boundary check for simpsons/src/crt_native.cpp.
// Exercises all five native CRT hooks (sub_82A3C440, sub_82A3CD80, sub_82A3D1D8,
// sub_8270A590, sub_82B74110) against byte-by-byte forward reference models over
// unaligned, zero-length, overlapping, stack-underflow, and 0xE0000000-boundary cases.

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "../../simpsons/src/crt_native.cpp"

namespace {

struct FallbackCounts {
  uint32_t memset_82A3C440 = 0;
  uint32_t memcpy_82A3CD80 = 0;
  uint32_t memcpy_82A3D1D8 = 0;
  uint32_t copy64_8270A590 = 0;
  uint32_t copywc_82B74110 = 0;
};

FallbackCounts g_fallbacks;

// Reference byte-by-byte guest memory access respecting physical host offset on Windows.
uint8_t* RefGuestByte(uint8_t* base, uint32_t addr) {
  return simpsons::GuestToHost(base, addr);
}

void RefForwardCopy(uint8_t* base, uint32_t dst, uint32_t src, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) {
    *RefGuestByte(base, dst + i) = *RefGuestByte(base, src + i);
  }
}

void RefMemset(uint8_t* base, uint32_t dst, uint8_t value, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) {
    *RefGuestByte(base, dst + i) = value;
  }
}

class SparseGuestSpace {
 public:
  bool Init() {
    // 4 GB virtual space + 0x10000 slack for the +0x1000 Windows physical offset at >= 0xE0000000.
    constexpr size_t kReserveBytes = 0x100010000ull;
#if defined(_WIN32)
    base_ = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, kReserveBytes, MEM_RESERVE, PAGE_NOACCESS));
    return base_ != nullptr;
#else
    void* p = mmap(nullptr, kReserveBytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
                   -1, 0);
    if (p == MAP_FAILED)
      return false;
    base_ = static_cast<uint8_t*>(p);
    return true;
#endif
  }

  ~SparseGuestSpace() {
    if (!base_)
      return;
#if defined(_WIN32)
    VirtualFree(base_, 0, MEM_RELEASE);
#else
    munmap(base_, 0x100010000ull);
#endif
  }

  bool CommitHostRange(uint64_t offset, size_t size) {
#if defined(_WIN32)
    return VirtualAlloc(base_ + offset, size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
    return mprotect(base_ + offset, size, PROT_READ | PROT_WRITE) == 0;
#endif
  }

  uint8_t* base() const { return base_; }

 private:
  uint8_t* base_ = nullptr;
};

int g_checks = 0;
int g_failures = 0;

void Check(bool cond, const char* label) {
  ++g_checks;
  if (!cond) {
    ++g_failures;
    std::fprintf(stderr, "FAIL: %s\n", label);
  }
}

}  // namespace

extern "C" {

REX_FUNC(__imp__sub_82A3C440) {
  ++g_fallbacks.memset_82A3C440;
  RefMemset(base, ctx.r3.u32, static_cast<uint8_t>(ctx.r4.u32 & 0xFFu), ctx.r5.u32);
}

REX_FUNC(__imp__sub_82A3CD80) {
  ++g_fallbacks.memcpy_82A3CD80;
  // Simulate guest std r3,-8(r1) only when the test actually mapped that stack slot.
  if (ctx.r1.u32 >= 0x10000u && ctx.r1.u32 < 0x20000u) {
    const uint64_t saved = std::byteswap(uint64_t(ctx.r3.u32));
    std::memcpy(RefGuestByte(base, ctx.r1.u32 - 8), &saved, sizeof(saved));
  }
  RefForwardCopy(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

REX_FUNC(__imp__sub_82A3D1D8) {
  ++g_fallbacks.memcpy_82A3D1D8;
  RefForwardCopy(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

REX_FUNC(__imp__sub_8270A590) {
  ++g_fallbacks.copy64_8270A590;
  RefForwardCopy(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

REX_FUNC(__imp__sub_82B74110) {
  ++g_fallbacks.copywc_82B74110;
  RefForwardCopy(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

}  // extern "C"

int main(int argc, char** argv) {
  std::string output;
  if (argc == 3 && std::string_view(argv[1]) == "--output")
    output = argv[2];
  else if (argc != 1)
    return 2;

  SparseGuestSpace space;
  if (!space.Init()) {
    std::fprintf(stderr, "Failed to reserve sparse guest address space\n");
    return 1;
  }
  // Commit scratch arenas:
  // - 0x00010000..0x00030000: stack + copy scratch
  // - 0x82CF0000..0x82D00000: kCopyByteStep (0x82CFE4C0)
  // - 0xDFFF0000..0xE0020000: boundary across 0xE0000000 (covers +0x1000 Windows physical offset)
  if (!space.CommitHostRange(0x00010000ull, 0x20000) ||
      !space.CommitHostRange(0x82CF0000ull, 0x10000) ||
      !space.CommitHostRange(0xDFFF0000ull, 0x30000)) {
    std::fprintf(stderr, "Failed to commit scratch pages\n");
    return 1;
  }

  uint8_t* base = space.base();
  PPCContext ctx{};

  // --- 1. sub_82A3C440 (memset) ---
  {
    constexpr uint32_t kDst = 0x00012003u;
    std::memset(RefGuestByte(base, 0x00012000u), 0xAA, 256);
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = 0xDEADBE5Au;  // only low byte 0x5A should be used
    ctx.r5.u64 = 73;
    const uint32_t before = g_fallbacks.memset_82A3C440;
    sub_82A3C440(ctx, base);
    Check(g_fallbacks.memset_82A3C440 == before, "memset fast path used");
    Check(ctx.r3.u32 == kDst, "memset preserves r3");
    Check(*RefGuestByte(base, kDst - 1) == 0xAA && *RefGuestByte(base, kDst + 73) == 0xAA,
          "memset does not touch guard bytes");
    bool ok = true;
    for (uint32_t i = 0; i < 73; ++i)
      ok = ok && (*RefGuestByte(base, kDst + i) == 0x5A);
    Check(ok, "memset fills exact byte pattern");

    // Zero length.
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = 0xFF;
    ctx.r5.u64 = 0;
    sub_82A3C440(ctx, base);
    Check(*RefGuestByte(base, kDst) == 0x5A, "memset zero length is no-op");

    // Straddling 0xE0000000 must fall back.
    ctx.r3.u64 = 0xDFFFFFFCu;
    ctx.r4.u64 = 0x33;
    ctx.r5.u64 = 8;
    const uint32_t fb_before = g_fallbacks.memset_82A3C440;
    sub_82A3C440(ctx, base);
    Check(g_fallbacks.memset_82A3C440 == fb_before + 1, "memset straddling 0xE0000000 falls back");
    Check(*RefGuestByte(base, 0xDFFFFFFCu) == 0x33 && *RefGuestByte(base, 0xE0000003u) == 0x33,
          "memset straddling fallback wrote both sides");
  }

  // --- 2. sub_82A3CD80 (memcpy + std r3,-8(r1)) ---
  {
    constexpr uint32_t kSrc = 0x00014001u;
    constexpr uint32_t kDst = 0x00015003u;
    constexpr uint32_t kSp = 0x00018000u;
    for (uint32_t i = 0; i < 128; ++i)
      *RefGuestByte(base, kSrc + i) = static_cast<uint8_t>((i * 7 + 3) & 0xFF);
    std::memset(RefGuestByte(base, kDst), 0, 128);
    std::memset(RefGuestByte(base, kSp - 16), 0xCC, 16);

    ctx.r1.u64 = kSp;
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = kSrc;
    ctx.r5.u64 = 77;
    const uint32_t before = g_fallbacks.memcpy_82A3CD80;
    sub_82A3CD80(ctx, base);
    Check(g_fallbacks.memcpy_82A3CD80 == before, "memcpy_CD80 fast path used");
    Check(std::memcmp(RefGuestByte(base, kDst), RefGuestByte(base, kSrc), 77) == 0,
          "memcpy_CD80 unaligned copy matches");
    uint64_t saved_be = 0;
    std::memcpy(&saved_be, RefGuestByte(base, kSp - 8), sizeof(saved_be));
    Check(std::byteswap(saved_be) == uint64_t(kDst), "memcpy_CD80 stores big-endian dst at r1-8");

    // Forward overlap (src < dst < src + size): must fall back to repeating forward copy!
    constexpr uint32_t kOv = 0x00016000u;
    *RefGuestByte(base, kOv + 0) = 'A';
    *RefGuestByte(base, kOv + 1) = 'B';
    *RefGuestByte(base, kOv + 2) = 'C';
    *RefGuestByte(base, kOv + 3) = 'D';
    ctx.r1.u64 = kSp;
    ctx.r3.u64 = kOv + 2;
    ctx.r4.u64 = kOv;
    ctx.r5.u64 = 6;
    const uint32_t fb_ov = g_fallbacks.memcpy_82A3CD80;
    sub_82A3CD80(ctx, base);
    Check(g_fallbacks.memcpy_82A3CD80 == fb_ov + 1, "memcpy_CD80 forward overlap falls back");
    const uint8_t expected_ov[8] = {'A', 'B', 'A', 'B', 'A', 'B', 'A', 'B'};
    Check(std::memcmp(RefGuestByte(base, kOv), expected_ov, 8) == 0,
          "memcpy_CD80 forward overlap repeats pattern");

    // Backward overlap (dst < src < dst + size): safe on fast path.
    for (uint32_t i = 0; i < 16; ++i)
      *RefGuestByte(base, kOv + i) = static_cast<uint8_t>(0x10 + i);
    ctx.r1.u64 = kSp;
    ctx.r3.u64 = kOv;
    ctx.r4.u64 = kOv + 3;
    ctx.r5.u64 = 10;
    const uint32_t fb_back = g_fallbacks.memcpy_82A3CD80;
    sub_82A3CD80(ctx, base);
    Check(g_fallbacks.memcpy_82A3CD80 == fb_back, "memcpy_CD80 backward overlap uses fast path");
    bool back_ok = true;
    for (uint32_t i = 0; i < 10; ++i)
      back_ok = back_ok && (*RefGuestByte(base, kOv + i) == static_cast<uint8_t>(0x13 + i));
    Check(back_ok, "memcpy_CD80 backward overlap bytes match");

    // Critical Step 3 fix: r1 < 8 must NOT underflow; must fall back!
    ctx.r1.u64 = 4;
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = kSrc;
    ctx.r5.u64 = 16;
    const uint32_t fb_r1_low = g_fallbacks.memcpy_82A3CD80;
    sub_82A3CD80(ctx, base);
    Check(g_fallbacks.memcpy_82A3CD80 == fb_r1_low + 1, "memcpy_CD80 r1 < 8 falls back");

    // Critical Step 3 fix: r1 straddling 0xE0000000 (r1 = 0xE0000004 -> r1-8 = 0xDFFFFFFC) falls back!
    ctx.r1.u64 = 0xE0000004u;
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = kSrc;
    ctx.r5.u64 = 16;
    const uint32_t fb_r1_straddle = g_fallbacks.memcpy_82A3CD80;
    sub_82A3CD80(ctx, base);
    Check(g_fallbacks.memcpy_82A3CD80 == fb_r1_straddle + 1,
          "memcpy_CD80 r1 straddling 0xE0000000 falls back");

    // r1 == 0xE0000000 -> [0xDFFFFFF8, 0xE0000000) is entirely in OneHostRange (fast path OK).
    ctx.r1.u64 = 0xE0000000u;
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = kSrc;
    ctx.r5.u64 = 16;
    const uint32_t fb_r1_exact = g_fallbacks.memcpy_82A3CD80;
    sub_82A3CD80(ctx, base);
    Check(g_fallbacks.memcpy_82A3CD80 == fb_r1_exact,
          "memcpy_CD80 r1 == 0xE0000000 stays on fast path");
    std::memcpy(&saved_be, RefGuestByte(base, 0xDFFFFFF8u), sizeof(saved_be));
    Check(std::byteswap(saved_be) == uint64_t(kDst),
          "memcpy_CD80 writes saved dst cleanly at 0xDFFFFFF8");
  }

  // --- 3. sub_82A3D1D8 (simple memcpy) ---
  {
    constexpr uint32_t kSrc = 0x00014000u;
    constexpr uint32_t kDst = 0x00017005u;
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = kSrc;
    ctx.r5.u64 = 55;
    const uint32_t before = g_fallbacks.memcpy_82A3D1D8;
    sub_82A3D1D8(ctx, base);
    Check(g_fallbacks.memcpy_82A3D1D8 == before, "memcpy_D1D8 fast path used");
    Check(std::memcmp(RefGuestByte(base, kDst), RefGuestByte(base, kSrc), 55) == 0,
          "memcpy_D1D8 bytes match");

    // Straddling source falls back.
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = 0xDFFFFFFCu;
    ctx.r5.u64 = 8;
    sub_82A3D1D8(ctx, base);
    Check(g_fallbacks.memcpy_82A3D1D8 == before + 1, "memcpy_D1D8 straddling src falls back");
  }

  // --- 4. sub_8270A590 (64-byte block copy) ---
  {
    constexpr uint32_t kSrc = 0x00019000u;
    constexpr uint32_t kDst = 0x0001A000u;
    for (uint32_t i = 0; i < 192; ++i)
      *RefGuestByte(base, kSrc + i) = static_cast<uint8_t>((i * 13 + 5) & 0xFF);
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = kSrc;
    ctx.r5.u64 = 192;
    const uint32_t before = g_fallbacks.copy64_8270A590;
    sub_8270A590(ctx, base);
    Check(g_fallbacks.copy64_8270A590 == before, "copy64 multiple of 64 uses fast path");
    Check(std::memcmp(RefGuestByte(base, kDst), RefGuestByte(base, kSrc), 192) == 0,
          "copy64 bytes match");

    // Non-multiple of 64 must fall back.
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = kSrc;
    ctx.r5.u64 = 65;
    sub_8270A590(ctx, base);
    Check(g_fallbacks.copy64_8270A590 == before + 1, "copy64 non-multiple of 64 falls back");
  }

  // --- 5. sub_82B74110 (write-combined copy with kCopyByteStep == 1 check) ---
  {
    constexpr uint32_t kSrc = 0x0001B000u;
    constexpr uint32_t kDst = 0x0001C000u;
    for (uint32_t i = 0; i < 96; ++i)
      *RefGuestByte(base, kSrc + i) = static_cast<uint8_t>((i * 17 + 1) & 0xFF);

    // Step == 1 -> fast path.
    simpsons::StoreGuestU32(base, 0x82CFE4C0u, 1u);
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = kSrc;
    ctx.r5.u64 = 96;
    const uint32_t before = g_fallbacks.copywc_82B74110;
    sub_82B74110(ctx, base);
    Check(g_fallbacks.copywc_82B74110 == before, "copywc step==1 uses fast path");
    Check(std::memcmp(RefGuestByte(base, kDst), RefGuestByte(base, kSrc), 96) == 0,
          "copywc bytes match");

    // Step != 1 -> fallback.
    simpsons::StoreGuestU32(base, 0x82CFE4C0u, 2u);
    ctx.r3.u64 = kDst;
    ctx.r4.u64 = kSrc;
    ctx.r5.u64 = 96;
    sub_82B74110(ctx, base);
    Check(g_fallbacks.copywc_82B74110 == before + 1, "copywc step!=1 falls back");
  }

  const bool passed = g_failures == 0;
  std::string report = "{\"passed\":" + std::string(passed ? "true" : "false") +
                       ",\"scope\":\"native crt hooks differential check\",\"checks\":" +
                       std::to_string(g_checks) + ",\"failures\":" +
                       std::to_string(g_failures) + "}\n";
  std::fputs(report.c_str(), stdout);
  if (!output.empty()) {
    std::ofstream file(output);
    file << report;
    if (!file)
      return 2;
  }
  return passed ? 0 : 1;
}
