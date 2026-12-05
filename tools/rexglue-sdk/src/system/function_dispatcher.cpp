/**
 * @file        system/function_dispatcher.cpp
 * @brief       Guest function dispatch coordinator for recompiled code
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Derived from Xenia's runtime::Processor (Ben Vanik, 2020).
 *              Stripped of emulation-era dead code and renamed to reflect its
 *              role as a function dispatch table rather than a CPU emulator.
 */

#include <algorithm>
#include <bit>

#include <rex/assert.h>
#include <rex/dbg.h>
#include <rex/logging.h>
#include <rex/perf/counter.h>
#include <rex/memory.h>
#include <rex/ppc/context.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/thread_state.h>

namespace rex::runtime {

namespace {

FunctionDispatcher* GetBoundFunctionDispatcher() {
  Runtime* runtime = Runtime::instance();
  return runtime ? runtime->function_dispatcher() : nullptr;
}

uint32_t ComputeExecuteStackPad(size_t total_slots) {
  constexpr uint32_t kMinPad = 64 + 112;
  const size_t stack_slots = total_slots > 8 ? (total_slots - 8) : 0;
  const size_t required = 0x50u + stack_slots * 8u;
  const size_t aligned = (required + 15u) & ~size_t(15u);
  return static_cast<uint32_t>(std::max<size_t>(kMinPad, aligned));
}

PPCRegister* IntegerArgRegister(PPCContext* ctx, size_t slot) {
  switch (slot) {
    case 0:
      return &ctx->r3;
    case 1:
      return &ctx->r4;
    case 2:
      return &ctx->r5;
    case 3:
      return &ctx->r6;
    case 4:
      return &ctx->r7;
    case 5:
      return &ctx->r8;
    case 6:
      return &ctx->r9;
    case 7:
      return &ctx->r10;
    default:
      return nullptr;
  }
}

PPCRegister* FloatArgRegister(PPCContext* ctx, size_t fp_index) {
  switch (fp_index) {
    case 0:
      return &ctx->f1;
    case 1:
      return &ctx->f2;
    case 2:
      return &ctx->f3;
    case 3:
      return &ctx->f4;
    case 4:
      return &ctx->f5;
    case 5:
      return &ctx->f6;
    case 6:
      return &ctx->f7;
    case 7:
      return &ctx->f8;
    case 8:
      return &ctx->f9;
    case 9:
      return &ctx->f10;
    case 10:
      return &ctx->f11;
    case 11:
      return &ctx->f12;
    case 12:
      return &ctx->f13;
    default:
      return nullptr;
  }
}

}  // namespace

static void InvalidFunctionTrap(PPCContext& ctx, uint8_t* /*base*/) {
  REX_FATAL("Call to invalid or unregistered function at guest address 0x{:08X}",
            ctx.last_indirect_target);
}

PPCFunc* ResolveIndirectFunction(uint32_t guest_address) {
  FunctionDispatcher* dispatcher = GetBoundFunctionDispatcher();
  if (!dispatcher) {
    return &InvalidFunctionTrap;
  }

  if (PPCFunc* func = dispatcher->GetFunction(guest_address)) {
    return func;
  }

  return &InvalidFunctionTrap;
}

FunctionDispatcher::FunctionDispatcher(rex::memory::Memory* memory, ExportResolver* export_resolver)
    : memory_(memory), export_resolver_(export_resolver) {}

FunctionDispatcher::~FunctionDispatcher() = default;

bool FunctionDispatcher::Execute(ThreadState* thread_state, uint32_t address, uint32_t stack_pad) {
  SCOPE_profile_cpu_f("cpu");
  PROFILE_FUNCTION_DISPATCHED();

  PPCFunc* fn = GetFunction(address);
  if (!fn) {
    REXCPU_ERROR("Execute({:08X}): function not in function table", address);
    return false;
  }

  auto* ctx = thread_state->context();
  auto* previous_thread_state = ThreadState::Get();

  // Rebind the active guest thread for cross-module callbacks.
  ThreadState::Bind(thread_state);

  // Pad out stack a bit, as some games seem to overwrite the caller by about 16 to 32b.
  ctx->r1.u64 -= stack_pad;

  uint64_t previous_lr = ctx->lr;
  ctx->lr = 0xBCBCBCBC;

  // Save/restore host FP control register so guest rounding/FTZ changes cannot leak to host code.
  const uint32_t saved_csr = ctx->fpscr.getcsr();
  fn(*ctx, memory_->virtual_membase());
  ctx->fpscr.setcsr(saved_csr);

  ctx->lr = previous_lr;
  ctx->r1.u64 += stack_pad;
  ThreadState::Bind(previous_thread_state);

  return true;
}

uint64_t FunctionDispatcher::Execute(ThreadState* thread_state, uint32_t address, uint64_t args[],
                                     size_t arg_count) {
  SCOPE_profile_cpu_f("cpu");

  auto* ctx = thread_state->context();

  const size_t reg_args = std::min<size_t>(arg_count, 8);
  for (size_t i = 0; i < reg_args; ++i) {
    IntegerArgRegister(ctx, i)->u64 = args[i];
  }

  const uint32_t stack_pad = ComputeExecuteStackPad(arg_count);
  if (arg_count > 8) {
    // Xbox 360 PPC64 ABI: stack parameter slots are 8-byte big-endian doublewords
    // starting at callee_sp + 0x50. Storing full 64-bit values places the low 32 bits
    // at +0x54, so both 64-bit (ld) and 32-bit (lwz) guest loads read the right value.
    const uint32_t callee_sp = static_cast<uint32_t>(ctx->r1.u64) - stack_pad;
    for (size_t i = 8; i < arg_count; ++i) {
      const uint32_t slot_addr = callee_sp + 0x50u + static_cast<uint32_t>((i - 8) * 8);
      memory::store_and_swap<uint64_t>(memory_->TranslateVirtual(slot_addr), args[i]);
    }
  }

  if (!Execute(thread_state, address, stack_pad)) {
    return 0xDEADBABE;
  }
  return ctx->r3.u64;
}

uint64_t FunctionDispatcher::Execute(ThreadState* thread_state, uint32_t address,
                                     std::span<const CallArg> args) {
  SCOPE_profile_cpu_f("cpu");

  auto* ctx = thread_state->context();
  const uint32_t stack_pad = ComputeExecuteStackPad(args.size());
  const uint32_t callee_sp = static_cast<uint32_t>(ctx->r1.u64) - stack_pad;

  size_t slot = 0;
  size_t fp_index = 0;
  for (const CallArg& arg : args) {
    switch (arg.kind) {
      case CallArg::Kind::kInt: {
        if (slot < 8) {
          IntegerArgRegister(ctx, slot)->u64 = arg.raw;
        } else {
          const uint32_t slot_addr = callee_sp + 0x50u + static_cast<uint32_t>((slot - 8) * 8);
          memory::store_and_swap<uint64_t>(memory_->TranslateVirtual(slot_addr), arg.raw);
        }
        ++slot;
        break;
      }
      case CallArg::Kind::kFloat: {
        const float value = std::bit_cast<float>(static_cast<uint32_t>(arg.raw));
        if (fp_index < 13) {
          FloatArgRegister(ctx, fp_index)->f64 = static_cast<double>(value);
          ++fp_index;
        }
        if (slot >= 8) {
          // Big-endian right-justified 32-bit float at slot_addr + 4 (upper 32 bits zeroed).
          const uint32_t slot_addr = callee_sp + 0x50u + static_cast<uint32_t>((slot - 8) * 8);
          memory::store_and_swap<uint64_t>(memory_->TranslateVirtual(slot_addr),
                                           static_cast<uint64_t>(static_cast<uint32_t>(arg.raw)));
        }
        ++slot;
        break;
      }
      case CallArg::Kind::kDouble: {
        const double value = std::bit_cast<double>(arg.raw);
        if (fp_index < 13) {
          FloatArgRegister(ctx, fp_index)->f64 = value;
          ++fp_index;
        }
        if (slot >= 8) {
          const uint32_t slot_addr = callee_sp + 0x50u + static_cast<uint32_t>((slot - 8) * 8);
          memory::store_and_swap<uint64_t>(memory_->TranslateVirtual(slot_addr), arg.raw);
        }
        ++slot;
        break;
      }
    }
  }

  if (!Execute(thread_state, address, stack_pad)) {
    return 0xDEADBABE;
  }
  return ctx->r3.u64;
}

uint64_t FunctionDispatcher::ExecuteInterrupt(ThreadState* thread_state, uint32_t address,
                                              uint64_t args[], size_t arg_count) {
  SCOPE_profile_cpu_f("cpu");
  PROFILE_INTERRUPT_DISPATCHED();

  // Hold the global lock during interrupt dispatch.
  auto global_lock = global_critical_region_.Acquire();

  auto* ctx = thread_state->context();
  assert_true(arg_count <= 5);

  if (arg_count > 0)
    ctx->r3.u64 = args[0];
  if (arg_count > 1)
    ctx->r4.u64 = args[1];
  if (arg_count > 2)
    ctx->r5.u64 = args[2];
  if (arg_count > 3)
    ctx->r6.u64 = args[3];
  if (arg_count > 4)
    ctx->r7.u64 = args[4];

  // TLS ptr must be zero during interrupts. Some games check this and early-exit
  // routines when under interrupts.
  auto pcr_address = memory_->TranslateVirtual(static_cast<uint32_t>(ctx->r13.u64));
  uint32_t old_tls_ptr = memory::load_and_swap<uint32_t>(pcr_address);
  memory::store_and_swap<uint32_t>(pcr_address, 0);

  if (!Execute(thread_state, address)) {
    return 0xDEADBABE;
  }

  // Restore TLS ptr.
  memory::store_and_swap<uint32_t>(pcr_address, old_tls_ptr);

  return ctx->r3.u64;
}

// rexglue function table management

bool FunctionDispatcher::InitializeFunctionTable(uint32_t code_base, uint32_t code_size,
                                                 uint32_t image_base, uint32_t image_size,
                                                 bool is_entrypoint) {
  std::lock_guard<std::recursive_mutex> lock(dispatch_mutex_);

  if (is_entrypoint && entrypoint_code_base_ != 0) {
    REXLOG_ERROR("InitializeFunctionTable: entrypoint already registered at {:08X}",
                 entrypoint_code_base_);
    return false;
  }

  uint32_t new_table_end = image_base + image_size + (code_size + kThunkReserveSize) * 2;
  uint32_t new_code_end = code_base + code_size + kThunkReserveSize;
  for (const auto& existing : module_tables_) {
    uint32_t existing_table_end =
        existing.image_base + existing.image_size + (existing.code_size + kThunkReserveSize) * 2;
    uint32_t existing_code_end = existing.code_base + existing.code_size + kThunkReserveSize;
    if (image_base < existing_table_end && new_table_end > existing.image_base) {
      REXLOG_ERROR("Module image range [{:08X}, {:08X}) overlaps existing [{:08X}, {:08X})",
                   image_base, new_table_end, existing.image_base, existing_table_end);
      return false;
    }
    if (code_base < existing_code_end && new_code_end > existing.code_base) {
      REXLOG_ERROR("Module code range [{:08X}, {:08X}) overlaps existing [{:08X}, {:08X})",
                   code_base, new_code_end, existing.code_base, existing_code_end);
      return false;
    }
  }

  if (!memory_->InitializeFunctionTable(code_base, code_size, image_base, image_size)) {
    REXLOG_ERROR("Failed to initialize guest memory function table");
    return false;
  }

  module_tables_.push_back({
      .code_base = code_base,
      .code_size = code_size,
      .image_base = image_base,
      .image_size = image_size,
      .next_thunk_address = code_base + code_size,
      .thunk_limit = code_base + code_size + kThunkReserveSize,
  });

  if (is_entrypoint) {
    entrypoint_code_base_ = code_base;
  }

  REXLOG_INFO("Function table initialized for module: code={:08X}-{:08X}, image={:08X}-{:08X}",
              code_base, code_base + code_size, image_base, image_base + image_size);
  return true;
}

FunctionDispatcher::ModuleTableInfo* FunctionDispatcher::FindModuleByAddress(
    uint32_t guest_address) {
  for (auto& mod : module_tables_) {
    if (guest_address >= mod.code_base && guest_address < mod.thunk_limit) {
      return &mod;
    }
  }
  return nullptr;
}

uint32_t FunctionDispatcher::FindCallerModuleBase(uint32_t guest_address) {
  std::lock_guard<std::recursive_mutex> lock(dispatch_mutex_);
  if (auto* mod = FindModuleByAddress(guest_address)) {
    return mod->code_base;
  }
  return 0;
}

bool FunctionDispatcher::SetFunction(uint32_t guest_address, ::PPCFunc* func) {
  std::lock_guard<std::recursive_mutex> lock(dispatch_mutex_);
  assert_true(!module_tables_.empty());

  if (!FindModuleByAddress(guest_address)) {
    REXLOG_ERROR("SetFunction: address {:08X} outside all registered module ranges", guest_address);
    return false;
  }

  function_table_[guest_address] = func;

  if (!memory_->SetFunction(guest_address, func)) {
    REXLOG_ERROR("SetFunction: dispatcher / Memory module-table state out of sync at {:08X}",
                 guest_address);
    function_table_.erase(guest_address);
    return false;
  }

  if (recording_) {
    recording_addresses_.push_back(guest_address);
  }
  return true;
}

::PPCFunc* FunctionDispatcher::GetFunction(uint32_t guest_address) {
  std::lock_guard<std::recursive_mutex> lock(dispatch_mutex_);
  auto it = function_table_.find(guest_address);
  if (it != function_table_.end()) {
    return it->second;
  }
  return nullptr;
}

uint32_t FunctionDispatcher::AllocateThunk(::PPCFunc* func, uint32_t caller_address) {
  std::lock_guard<std::recursive_mutex> lock(dispatch_mutex_);
  auto* mod = FindModuleByAddress(caller_address);
  if (!mod) {
    if (caller_address != 0) {
      REXLOG_ERROR("AllocateThunk: caller_address {:08X} not in any registered module",
                   caller_address);
      return 0;
    }
    if (entrypoint_code_base_ == 0) {
      REXLOG_ERROR("AllocateThunk: caller_address=0 but no entrypoint registered");
      return 0;
    }
    mod = FindModuleByAddress(entrypoint_code_base_);
    if (!mod) {
      REXLOG_ERROR("AllocateThunk: entrypoint code_base {:08X} not in module_tables_",
                   entrypoint_code_base_);
      return 0;
    }
  }

  if (mod->next_thunk_address >= mod->thunk_limit) {
    REXLOG_ERROR("Thunk address space exhausted for module at {:08X}", mod->code_base);
    return 0;
  }
  uint32_t addr = mod->next_thunk_address;
  mod->next_thunk_address += 4;
  if (!SetFunction(addr, func)) {
    mod->next_thunk_address -= 4;
    return 0;
  }
  return addr;
}

void FunctionDispatcher::RegisterModule(const std::string& module_id, uint32_t code_base,
                                        RegisterFn register_func) {
  std::lock_guard<std::recursive_mutex> lock(dispatch_mutex_);
  if (recording_) {
    REX_FATAL("RegisterModule called while already recording (re-entrancy)");
    return;
  }

  if (module_addresses_.find(module_id) != module_addresses_.end()) {
    REXLOG_WARN("RegisterModule: '{}' is already registered; cleaning up prior batch", module_id);
    UnregisterModule(module_id);
  }

  REXLOG_INFO("Registering module: {} (code_base={:08X})", module_id, code_base);

  recording_addresses_.clear();
  recording_ = true;

  struct RecordingGuard {
    FunctionDispatcher* self;
    ~RecordingGuard() {
      self->recording_ = false;
      self->recording_addresses_.clear();
    }
  } guard{this};

  register_func(this);

  ModuleRegistration reg;
  reg.code_base = code_base;
  reg.addresses = std::move(recording_addresses_);

  size_t count = reg.addresses.size();
  module_addresses_[module_id] = std::move(reg);

  REXLOG_INFO("Module '{}' registered {} functions", module_id, count);
}

std::optional<std::pair<uint32_t, uint32_t>> FunctionDispatcher::UnregisterModule(
    const std::string& module_id) {
  std::lock_guard<std::recursive_mutex> lock(dispatch_mutex_);
  auto it = module_addresses_.find(module_id);
  if (it == module_addresses_.end()) {
    REXLOG_WARN("UnregisterModule: module '{}' not found", module_id);
    return std::nullopt;
  }

  REXLOG_INFO("Unregistering module: {} ({} functions)", module_id, it->second.addresses.size());

  auto table_it = std::find_if(module_tables_.begin(), module_tables_.end(),
                               [code_base = it->second.code_base](const ModuleTableInfo& mti) {
                                 return mti.code_base == code_base;
                               });

  for (uint32_t addr : it->second.addresses) {
    function_table_.erase(addr);
    memory_->SetFunction(addr, nullptr);
  }

  std::optional<std::pair<uint32_t, uint32_t>> cleared_range;
  if (table_it != module_tables_.end()) {
    uint32_t pool_start = table_it->code_base + table_it->code_size;
    uint32_t pool_end = table_it->next_thunk_address;
    for (uint32_t addr = pool_start; addr < pool_end; addr += 4) {
      function_table_.erase(addr);
      memory_->SetFunction(addr, nullptr);
    }
    cleared_range = std::make_pair(pool_start, pool_end);

    if (table_it->code_base == entrypoint_code_base_) {
      entrypoint_code_base_ = 0;
    }
    memory_->DestroyFunctionTable(table_it->code_base);
    module_tables_.erase(table_it);
  }

  module_addresses_.erase(it);

  return cleared_range;
}

}  // namespace rex::runtime
