#pragma once

#include <csetjmp>
#include <cstdint>
#include <cstdlib>
#include <unordered_map>

#ifndef REX_PPC_GUEST_JUMP_DEFINED
#define REX_PPC_GUEST_JUMP_DEFINED

// Thread-local intrusive LIFO cleanup stack so RAII guards (such as
// GuestContextScope) still restore host/guest state if a guest callee
// longjmps across them.
struct PPCJumpCleanupNode {
  void (*fn)(void*) = nullptr;
  void* arg = nullptr;
  PPCJumpCleanupNode* prev = nullptr;
};

inline PPCJumpCleanupNode*& ppc_jmp_cleanup_head() {
  static thread_local PPCJumpCleanupNode* head = nullptr;
  return head;
}

// Optional thread-local lock-depth and release hooks so ppc_longjmp can unwind
// any global interrupt locks acquired after the matching ppc_setjmp.
struct PPCJumpLockHooks {
  int32_t (*get_depth)() = nullptr;
  void (*release_one)() = nullptr;
};

inline PPCJumpLockHooks& ppc_jmp_lock_hooks() {
  static thread_local PPCJumpLockHooks hooks{};
  return hooks;
}

inline void ppc_register_jmp_lock_hooks(int32_t (*get_depth)(), void (*release_one)()) {
  auto& hooks = ppc_jmp_lock_hooks();
  hooks.get_depth = get_depth;
  hooks.release_one = release_one;
}

class PPCJumpCleanupGuard {
 public:
  PPCJumpCleanupGuard(void (*fn)(void*), void* arg) : node_{fn, arg, ppc_jmp_cleanup_head()} {
    ppc_jmp_cleanup_head() = &node_;
  }
  ~PPCJumpCleanupGuard() {
    if (ppc_jmp_cleanup_head() == &node_) {
      ppc_jmp_cleanup_head() = node_.prev;
    }
  }
  PPCJumpCleanupGuard(const PPCJumpCleanupGuard&) = delete;
  PPCJumpCleanupGuard& operator=(const PPCJumpCleanupGuard&) = delete;

 private:
  PPCJumpCleanupNode node_;
};

// Windows setjmp saves XMM registers with aligned stores. Some toolchains
// give jmp_buf only 8-byte type alignment, so a map value needs an explicit
// 16-byte boundary regardless of the guest key that precedes it.
struct alignas(16) PPCJumpBuffer {
  jmp_buf value;
  int32_t saved_lock_depth = 0;
  PPCJumpCleanupNode* saved_cleanup_head = nullptr;
};

inline std::unordered_map<uint32_t, PPCJumpBuffer>& get_jmp_buf_map() {
  static thread_local std::unordered_map<uint32_t, PPCJumpBuffer> map;
  return map;
}

inline PPCJumpBuffer& ppc_prepare_jmp_buf(uint32_t guest_buf_addr) {
  auto& buf = get_jmp_buf_map()[guest_buf_addr];
  const auto& hooks = ppc_jmp_lock_hooks();
  buf.saved_lock_depth = hooks.get_depth ? hooks.get_depth() : 0;
  buf.saved_cleanup_head = ppc_jmp_cleanup_head();
  return buf;
}

#define ppc_setjmp(guest_buf_addr) (setjmp(::ppc_prepare_jmp_buf((guest_buf_addr)).value))

[[noreturn]] inline void ppc_longjmp(uint32_t guest_buf_addr, int val) {
  auto& map = get_jmp_buf_map();
  auto it = map.find(guest_buf_addr);
  if (it != map.end()) {
    auto& buf = it->second;
    // Unwind any RAII cleanups registered since ppc_setjmp in strict LIFO order.
    auto& head = ppc_jmp_cleanup_head();
    while (head && head != buf.saved_cleanup_head) {
      PPCJumpCleanupNode* node = head;
      head = node->prev;
      if (node->fn) {
        node->fn(node->arg);
      }
    }
    // Release any global interrupt locks acquired since ppc_setjmp.
    const auto& hooks = ppc_jmp_lock_hooks();
    if (hooks.get_depth && hooks.release_one) {
      while (hooks.get_depth() > buf.saved_lock_depth) {
        hooks.release_one();
      }
    }
    longjmp(buf.value, val);
  }
  std::abort();
}

#endif  // REX_PPC_GUEST_JUMP_DEFINED
