/**
 * @file        tests/unit/system/function_dispatcher_test.cpp
 * @brief       Unit tests for caller-aware thunk allocation and unregister cleanup
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include <array>
#include <bit>
#include <catch2/catch_test_macros.hpp>

#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/export_resolver.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/xmemory.h>

namespace {

rex::memory::Memory& GetTestMemory() {
  static rex::memory::Memory memory;
  static bool initialized = false;
  if (!initialized) {
    rex::InitLogging();
    REQUIRE(memory.Initialize());
    initialized = true;
  }
  return memory;
}

void DummyFn(PPCContext&, uint8_t*) {}

}  // namespace

TEST_CASE("FunctionDispatcher: caller_address routes thunk to caller's module pool",
          "[runtime][dispatcher]") {
  auto& memory = GetTestMemory();
  rex::runtime::ExportResolver resolver;
  rex::runtime::FunctionDispatcher dispatcher(&memory, &resolver);

  constexpr uint32_t kModA = 0x82000000u;
  constexpr uint32_t kCodeSize = 0x10000u;
  constexpr uint32_t kImageSize = 0x100000u;

  REQUIRE(dispatcher.InitializeFunctionTable(kModA, kCodeSize, kModA, kImageSize));

  constexpr uint32_t kModB = 0x83000000u;
  REQUIRE(dispatcher.InitializeFunctionTable(kModB, kCodeSize, kModB, kImageSize));

  uint32_t thunk_a = dispatcher.AllocateThunk(&DummyFn, kModA + 0x100);
  uint32_t thunk_b = dispatcher.AllocateThunk(&DummyFn, kModB + 0x100);

  CHECK(thunk_a >= kModA + kCodeSize);
  CHECK(thunk_a < kModA + kCodeSize + rex::runtime::FunctionDispatcher::kThunkReserveSize);
  CHECK(thunk_b >= kModB + kCodeSize);
  CHECK(thunk_b < kModB + kCodeSize + rex::runtime::FunctionDispatcher::kThunkReserveSize);

  CHECK(dispatcher.GetFunction(thunk_a) == &DummyFn);
  CHECK(dispatcher.GetFunction(thunk_b) == &DummyFn);
}

TEST_CASE("FunctionDispatcher: AllocateThunk(0) uses the entrypoint pool only when explicit",
          "[runtime][dispatcher]") {
  // caller_address=0 is reserved for host-initiated allocations that have no
  // guest caller (the entrypoint wiring its own __imp__* exports during
  // setup). It must land in the entrypoint module's pool.
  auto& memory = GetTestMemory();
  rex::runtime::ExportResolver resolver;
  rex::runtime::FunctionDispatcher dispatcher(&memory, &resolver);

  constexpr uint32_t kModA = 0x84000000u;
  constexpr uint32_t kCodeSize = 0x10000u;
  constexpr uint32_t kImageSize = 0x100000u;

  REQUIRE(dispatcher.InitializeFunctionTable(kModA, kCodeSize, kModA, kImageSize,
                                             /*is_entrypoint=*/true));

  uint32_t thunk = dispatcher.AllocateThunk(&DummyFn, 0);
  CHECK(thunk >= kModA + kCodeSize);
  CHECK(thunk < kModA + kCodeSize + rex::runtime::FunctionDispatcher::kThunkReserveSize);
}

TEST_CASE("FunctionDispatcher: AllocateThunk(0) rejects when no entrypoint registered",
          "[runtime][dispatcher]") {
  auto& memory = GetTestMemory();
  rex::runtime::ExportResolver resolver;
  rex::runtime::FunctionDispatcher dispatcher(&memory, &resolver);

  constexpr uint32_t kModA = 0x88000000u;
  constexpr uint32_t kCodeSize = 0x10000u;
  constexpr uint32_t kImageSize = 0x100000u;

  REQUIRE(dispatcher.InitializeFunctionTable(kModA, kCodeSize, kModA, kImageSize));

  CHECK(dispatcher.AllocateThunk(&DummyFn, 0) == 0);
}

TEST_CASE("FunctionDispatcher: AllocateThunk rejects caller_address outside any module",
          "[runtime][dispatcher]") {
  auto& memory = GetTestMemory();
  rex::runtime::ExportResolver resolver;
  rex::runtime::FunctionDispatcher dispatcher(&memory, &resolver);

  constexpr uint32_t kModA = 0x86000000u;
  constexpr uint32_t kCodeSize = 0x10000u;
  constexpr uint32_t kImageSize = 0x100000u;

  REQUIRE(dispatcher.InitializeFunctionTable(kModA, kCodeSize, kModA, kImageSize));

  // A non-zero caller_address that doesn't fall inside any module is a bug
  // in the caller: the right answer is to refuse, not to silently route the
  // thunk to the entrypoint pool.
  uint32_t thunk = dispatcher.AllocateThunk(&DummyFn, 0xDEADBEEFu);
  CHECK(thunk == 0);
}

namespace {
constexpr uint32_t kRegisterModBase = 0x85000000u;
void RegisterOne(rex::runtime::IModuleRegistrar* registrar) {
  registrar->SetFunction(kRegisterModBase + 0x10, &DummyFn);
}
}  // namespace

TEST_CASE("FunctionDispatcher: UnregisterModule clears pool and slots", "[runtime][dispatcher]") {
  auto& memory = GetTestMemory();
  rex::runtime::ExportResolver resolver;
  rex::runtime::FunctionDispatcher dispatcher(&memory, &resolver);

  constexpr uint32_t kCodeSize = 0x10000u;
  constexpr uint32_t kImageSize = 0x100000u;

  REQUIRE(dispatcher.InitializeFunctionTable(kRegisterModBase, kCodeSize, kRegisterModBase,
                                             kImageSize));

  dispatcher.RegisterModule("modA", kRegisterModBase, &RegisterOne);

  uint32_t thunk = dispatcher.AllocateThunk(&DummyFn, kRegisterModBase + 0x100);
  REQUIRE(thunk != 0);
  REQUIRE(dispatcher.GetFunction(kRegisterModBase + 0x10) == &DummyFn);
  REQUIRE(dispatcher.GetFunction(thunk) == &DummyFn);

  auto cleared = dispatcher.UnregisterModule("modA");
  REQUIRE(cleared.has_value());
  CHECK(cleared->first == kRegisterModBase + kCodeSize);
  CHECK(cleared->second == thunk + 4);
  CHECK(dispatcher.GetFunction(kRegisterModBase + 0x10) == nullptr);
  CHECK(dispatcher.GetFunction(thunk) == nullptr);

  // Re-init must succeed: UnregisterModule destroys the per-module table so the
  // same code range can be reloaded without tripping the overlap check.
  REQUIRE(dispatcher.InitializeFunctionTable(kRegisterModBase, kCodeSize, kRegisterModBase,
                                             kImageSize));
  uint32_t thunk_after = dispatcher.AllocateThunk(&DummyFn, kRegisterModBase + 0x100);
  CHECK(thunk_after == thunk);
}

TEST_CASE("FunctionDispatcher: UnregisterModule on unknown id returns nullopt",
          "[runtime][dispatcher]") {
  auto& memory = GetTestMemory();
  rex::runtime::ExportResolver resolver;
  rex::runtime::FunctionDispatcher dispatcher(&memory, &resolver);
  CHECK_FALSE(dispatcher.UnregisterModule("nope").has_value());
}

namespace {

struct CapturedStackArgs {
  uint64_t reg_args[8]{};
  uint64_t stack_arg8_u64 = 0;
  uint32_t stack_arg8_lo32 = 0;
  uint64_t stack_arg9_u64 = 0;
  uint32_t stack_arg9_lo32 = 0;
};

CapturedStackArgs g_captured_stack_args;

void CaptureStackArgsFn(PPCContext& ctx, uint8_t* base) {
  g_captured_stack_args = {};
  g_captured_stack_args.reg_args[0] = ctx.r3.u64;
  g_captured_stack_args.reg_args[1] = ctx.r4.u64;
  g_captured_stack_args.reg_args[2] = ctx.r5.u64;
  g_captured_stack_args.reg_args[3] = ctx.r6.u64;
  g_captured_stack_args.reg_args[4] = ctx.r7.u64;
  g_captured_stack_args.reg_args[5] = ctx.r8.u64;
  g_captured_stack_args.reg_args[6] = ctx.r9.u64;
  g_captured_stack_args.reg_args[7] = ctx.r10.u64;
  // Xbox 360 PPC64 ABI: stack arg slots are 8-byte big-endian doublewords
  // starting at r1 + 0x50; low 32-bit word sits at r1 + 0x54.
  uint32_t sp = ctx.r1.u32;
  g_captured_stack_args.stack_arg8_u64 = rex::memory::load_and_swap<uint64_t>(base + sp + 0x50);
  g_captured_stack_args.stack_arg8_lo32 = rex::memory::load_and_swap<uint32_t>(base + sp + 0x54);
  g_captured_stack_args.stack_arg9_u64 = rex::memory::load_and_swap<uint64_t>(base + sp + 0x58);
  g_captured_stack_args.stack_arg9_lo32 = rex::memory::load_and_swap<uint32_t>(base + sp + 0x5C);
  ctx.r3.u64 = 0x1122334455667788ull;
}

}  // namespace

TEST_CASE("FunctionDispatcher: Execute passes full 64-bit integer stack arguments",
          "[runtime][dispatcher]") {
  auto& memory = GetTestMemory();
  rex::runtime::ExportResolver resolver;
  rex::runtime::FunctionDispatcher dispatcher(&memory, &resolver);

  constexpr uint32_t kModBase = 0x89000000u;
  constexpr uint32_t kCodeSize = 0x10000u;
  constexpr uint32_t kImageSize = 0x100000u;
  constexpr uint32_t kFnAddr = kModBase + 0x20u;
  REQUIRE(dispatcher.InitializeFunctionTable(kModBase, kCodeSize, kModBase, kImageSize));
  REQUIRE(dispatcher.SetFunction(kFnAddr, &CaptureStackArgsFn));

  // Allocate a virtual guest stack region (< 0x40000000, zero physical host offset).
  constexpr uint32_t kStackSize = 0x10000u;
  uint32_t stack_base = 0;
  auto* heap = memory.LookupHeap(0x00100000u);
  REQUIRE(heap != nullptr);
  REQUIRE(heap->Alloc(kStackSize, 0x1000,
                      rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit,
                      rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite, false,
                      &stack_base));
  REQUIRE(stack_base != 0);
  uint8_t* stack_host = memory.TranslateVirtual(stack_base);
  REQUIRE(stack_host != nullptr);
  // Fill stack with sentinel pattern so unwritten upper 32 bits are caught.
  std::memset(stack_host, 0xCC, kStackSize);
  REQUIRE(stack_host[0] == 0xCC);

  rex::runtime::ThreadState thread_state(1, stack_base + kStackSize - 0x100, 0, &memory);
  REQUIRE(thread_state.context() != nullptr);
  uint64_t args[10] = {
      0x0100000000000001ull, 0x0200000000000002ull, 0x0300000000000003ull,
      0x0400000000000004ull, 0x0500000000000005ull, 0x0600000000000006ull,
      0x0700000000000007ull, 0x0800000000000008ull, 0x123456789ABCDEF0ull,
      0xFEDCBA9876543210ull,
  };

  uint64_t ret = dispatcher.Execute(&thread_state, kFnAddr, args, 10);
  REQUIRE(ret == 0x1122334455667788ull);
  for (int i = 0; i < 8; ++i) {
    CHECK(g_captured_stack_args.reg_args[i] == args[i]);
  }
  CHECK(g_captured_stack_args.stack_arg8_u64 == 0x123456789ABCDEF0ull);
  CHECK(g_captured_stack_args.stack_arg8_lo32 == 0x9ABCDEF0u);
  CHECK(g_captured_stack_args.stack_arg9_u64 == 0xFEDCBA9876543210ull);
  CHECK(g_captured_stack_args.stack_arg9_lo32 == 0x76543210u);
}

namespace {

struct CapturedMixedArgs {
  uint64_t r3 = 0;
  uint64_t r4 = 0;
  uint64_t r6 = 0;
  double f[13]{};
  uint64_t stack_slot13_raw = 0;
  uint32_t stack_slot13_f32_bits = 0;
  uint64_t stack_slot14_f64_bits = 0;
  uint64_t stack_slot15_int = 0;
  uint32_t sp = 0;
};

CapturedMixedArgs g_captured_mixed_args;

void CaptureMixedArgsFn(PPCContext& ctx, uint8_t* base) {
  g_captured_mixed_args = {};
  g_captured_mixed_args.r3 = ctx.r3.u64;
  g_captured_mixed_args.r4 = ctx.r4.u64;
  g_captured_mixed_args.r6 = ctx.r6.u64;
  g_captured_mixed_args.f[0] = ctx.f1.f64;
  g_captured_mixed_args.f[1] = ctx.f2.f64;
  g_captured_mixed_args.f[2] = ctx.f3.f64;
  g_captured_mixed_args.f[3] = ctx.f4.f64;
  g_captured_mixed_args.f[4] = ctx.f5.f64;
  g_captured_mixed_args.f[5] = ctx.f6.f64;
  g_captured_mixed_args.f[6] = ctx.f7.f64;
  g_captured_mixed_args.f[7] = ctx.f8.f64;
  g_captured_mixed_args.f[8] = ctx.f9.f64;
  g_captured_mixed_args.f[9] = ctx.f10.f64;
  g_captured_mixed_args.f[10] = ctx.f11.f64;
  g_captured_mixed_args.f[11] = ctx.f12.f64;
  g_captured_mixed_args.f[12] = ctx.f13.f64;
  // Note: slot 13 is the 14th arg (index 13, stack offset 0x50 + 5*8 = 0x78)
  const uint32_t sp = ctx.r1.u32;
  g_captured_mixed_args.sp = sp;
  // For the 16-arg test below:
  // slots 0..1: int (r3, r4), slot 2: float (f1, skips r5), slot 3: int (r6),
  // slots 4..15: 12 floats/doubles -> f2..f13 (12 FPRs: total 13 FPRs used across slots 2, 4..15),
  // slot 16: 14th FP arg (float, stack only at 0x50 + 8*8 = 0x90 -> +4 = 0x94),
  // slot 17: 15th FP arg (double, stack only at 0x50 + 9*8 = 0x98),
  // slot 18: int (stack at 0x50 + 10*8 = 0xA0).
  g_captured_mixed_args.stack_slot13_raw =
      rex::memory::load_and_swap<uint64_t>(base + sp + 0x50 + (16 - 8) * 8);
  g_captured_mixed_args.stack_slot13_f32_bits =
      rex::memory::load_and_swap<uint32_t>(base + sp + 0x54 + (16 - 8) * 8);
  g_captured_mixed_args.stack_slot14_f64_bits =
      rex::memory::load_and_swap<uint64_t>(base + sp + 0x50 + (17 - 8) * 8);
  g_captured_mixed_args.stack_slot15_int =
      rex::memory::load_and_swap<uint64_t>(base + sp + 0x50 + (18 - 8) * 8);
  ctx.r3.u64 = 0xCAFEBABEull;
}

void MutateFpModeFn(PPCContext& ctx, uint8_t*) {
  // Switch host rounding mode to RZ (towards zero) and enable flush-to-zero.
  ctx.fpscr.storeFromGuest(0x1u);
  ctx.fpscr.enableFlushMode();
  ctx.r3.u64 = 1;
}

}  // namespace

TEST_CASE("FunctionDispatcher: Execute CallArg handles mixed int/float/double ABI and stack spill",
          "[runtime][dispatcher]") {
  auto& memory = GetTestMemory();
  rex::runtime::ExportResolver resolver;
  rex::runtime::FunctionDispatcher dispatcher(&memory, &resolver);

  constexpr uint32_t kModBase = 0x8A000000u;
  constexpr uint32_t kCodeSize = 0x10000u;
  constexpr uint32_t kImageSize = 0x100000u;
  constexpr uint32_t kFnAddr = kModBase + 0x20u;
  constexpr uint32_t kFpFnAddr = kModBase + 0x40u;
  REQUIRE(dispatcher.InitializeFunctionTable(kModBase, kCodeSize, kModBase, kImageSize));
  REQUIRE(dispatcher.SetFunction(kFnAddr, &CaptureMixedArgsFn));
  REQUIRE(dispatcher.SetFunction(kFpFnAddr, &MutateFpModeFn));

  constexpr uint32_t kStackSize = 0x10000u;
  uint32_t stack_base = 0;
  auto* heap = memory.LookupHeap(0x00100000u);
  REQUIRE(heap != nullptr);
  REQUIRE(heap->Alloc(kStackSize, 0x1000,
                      rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit,
                      rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite, false,
                      &stack_base));
  REQUIRE(stack_base != 0);
  uint8_t* stack_host = memory.TranslateVirtual(stack_base);
  std::memset(stack_host, 0xCC, kStackSize);

  const uint32_t caller_sp = stack_base + kStackSize - 0x100;
  // Write a sentinel word at caller_sp to verify stack args never clobber caller's frame.
  rex::memory::store_and_swap<uint64_t>(memory.TranslateVirtual(caller_sp), 0xDEADBEEFCAFE0001ull);

  rex::runtime::ThreadState thread_state(2, caller_sp, 0, &memory);
  using CallArg = rex::runtime::FunctionDispatcher::CallArg;
  const float spill_f32 = -12.75f;
  const double spill_f64 = 3.141592653589793;
  std::array<CallArg, 19> args = {
      CallArg::Int(0x1111000022223333ull),  // slot 0 -> r3
      CallArg::Int(0x4444555566667777ull),  // slot 1 -> r4
      CallArg::Float(1.5f),                 // slot 2 -> f1 (skips r5)
      CallArg::Int(0x88889999AAAABBBBull),  // slot 3 -> r6
      CallArg::Double(2.25),                // slot 4 -> f2
      CallArg::Double(3.25),                // slot 5 -> f3
      CallArg::Double(4.25),                // slot 6 -> f4
      CallArg::Double(5.25),                // slot 7 -> f5
      CallArg::Double(6.25),                // slot 8 -> f6
      CallArg::Double(7.25),                // slot 9 -> f7
      CallArg::Double(8.25),                // slot 10 -> f8
      CallArg::Double(9.25),                // slot 11 -> f9
      CallArg::Double(10.25),               // slot 12 -> f10
      CallArg::Double(11.25),               // slot 13 -> f11
      CallArg::Double(12.25),               // slot 14 -> f12
      CallArg::Double(13.25),               // slot 15 -> f13
      CallArg::Float(spill_f32),            // slot 16 -> stack (14th FP arg)
      CallArg::Double(spill_f64),           // slot 17 -> stack (15th FP arg)
      CallArg::Int(0x0123456789ABCDEFull),  // slot 18 -> stack (64-bit int)
  };

  uint64_t ret = dispatcher.Execute(&thread_state, kFnAddr, std::span<const CallArg>(args));
  REQUIRE(ret == 0xCAFEBABEull);
  CHECK((g_captured_mixed_args.sp & 15u) == 0u);
  CHECK(g_captured_mixed_args.r3 == 0x1111000022223333ull);
  CHECK(g_captured_mixed_args.r4 == 0x4444555566667777ull);
  CHECK(g_captured_mixed_args.r6 == 0x88889999AAAABBBBull);
  CHECK(g_captured_mixed_args.f[0] == 1.5);
  CHECK(g_captured_mixed_args.f[1] == 2.25);
  CHECK(g_captured_mixed_args.f[12] == 13.25);
  CHECK(g_captured_mixed_args.stack_slot13_raw == static_cast<uint64_t>(std::bit_cast<uint32_t>(spill_f32)));
  CHECK(g_captured_mixed_args.stack_slot13_f32_bits == std::bit_cast<uint32_t>(spill_f32));
  CHECK(g_captured_mixed_args.stack_slot14_f64_bits == std::bit_cast<uint64_t>(spill_f64));
  CHECK(g_captured_mixed_args.stack_slot15_int == 0x0123456789ABCDEFull);
  // Caller's stack frame sentinel must remain untouched.
  CHECK(rex::memory::load_and_swap<uint64_t>(memory.TranslateVirtual(caller_sp)) ==
        0xDEADBEEFCAFE0001ull);

  // Verify Execute saves and restores hardware FP control register.
  const uint32_t host_csr_before = thread_state.context()->fpscr.getcsr();
  uint64_t fp_ret = dispatcher.Execute(&thread_state, kFpFnAddr, nullptr, 0);
  REQUIRE(fp_ret == 1);
  CHECK(thread_state.context()->fpscr.getcsr() == host_csr_before);
}
