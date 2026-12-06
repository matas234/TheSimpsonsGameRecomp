/**
 * @file        ppc/memory.h
 * @brief       Unaligned-safe volatile big-endian guest memory access helpers
 */

#pragma once

#include <rex/platform.h>
#include <rex/types.h>
#if !REX_PLATFORM_WIN32
#include <unistd.h>
#endif

namespace rex::ppc {

// Host offset for the 0xE0000000 physical 4 KiB view when the host OS
// allocation granularity exceeds 4 KiB (Windows 64 KiB, Android 15+ 16 KiB,
// Apple Silicon 16 KiB, 64 KiB ARM64 Linux). Matches Memory::MapViews and
// PhysicalHeap::Initialize.
inline u32 phys_e000_host_offset() noexcept {
#if REX_PLATFORM_WIN32
  return 0x1000u;
#else
  static const u32 offset = (::getpagesize() > 0x1000) ? 0x1000u : 0u;
  return offset;
#endif
}

// 1-byte aligned, aliasing-safe integer types for guest memory accesses.
// Guest PowerPC loads/stores can target arbitrary byte offsets and may poll
// memory modified by other guest threads or host subsystems, so accesses must
// preserve volatile semantics while declaring align 1 to avoid C++ alignment
// and strict-aliasing UB under -O3 and UBSan.
typedef u16 unaligned_u16 __attribute__((aligned(1), may_alias));
typedef u32 unaligned_u32 __attribute__((aligned(1), may_alias));
typedef u64 unaligned_u64 __attribute__((aligned(1), may_alias));

static_assert(alignof(unaligned_u16) == 1, "unaligned_u16 must have 1-byte alignment");
static_assert(alignof(unaligned_u32) == 1, "unaligned_u32 must have 1-byte alignment");
static_assert(alignof(unaligned_u64) == 1, "unaligned_u64 must have 1-byte alignment");

[[gnu::always_inline]] inline u8 load_u8(const u8* ptr) noexcept {
  return *reinterpret_cast<const volatile u8*>(ptr);
}

[[gnu::always_inline]] inline u16 load_u16_be(const u8* ptr) noexcept {
  return __builtin_bswap16(*reinterpret_cast<const volatile unaligned_u16*>(ptr));
}

[[gnu::always_inline]] inline u32 load_u32_be(const u8* ptr) noexcept {
  return __builtin_bswap32(*reinterpret_cast<const volatile unaligned_u32*>(ptr));
}

[[gnu::always_inline]] inline u64 load_u64_be(const u8* ptr) noexcept {
  return __builtin_bswap64(*reinterpret_cast<const volatile unaligned_u64*>(ptr));
}

[[gnu::always_inline]] inline void store_u8(u8* ptr, u8 val) noexcept {
  *reinterpret_cast<volatile u8*>(ptr) = val;
}

[[gnu::always_inline]] inline void store_u16_be(u8* ptr, u16 val) noexcept {
  *reinterpret_cast<volatile unaligned_u16*>(ptr) = __builtin_bswap16(val);
}

[[gnu::always_inline]] inline void store_u32_be(u8* ptr, u32 val) noexcept {
  *reinterpret_cast<volatile unaligned_u32*>(ptr) = __builtin_bswap32(val);
}

[[gnu::always_inline]] inline void store_u64_be(u8* ptr, u64 val) noexcept {
  *reinterpret_cast<volatile unaligned_u64*>(ptr) = __builtin_bswap64(val);
}

}  // namespace rex::ppc
