#include "../../simpsons/src/guest_jump.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

std::recursive_mutex g_test_global_mutex;
thread_local int32_t g_test_lock_depth = 0;

int32_t TestGetLockDepth() {
  return g_test_lock_depth;
}

void TestEnterLock() {
  ppc_register_jmp_lock_hooks(&TestGetLockDepth, []() {
    --g_test_lock_depth;
    g_test_global_mutex.unlock();
  });
  g_test_global_mutex.lock();
  ++g_test_lock_depth;
}

void TestLeaveLock() {
  --g_test_lock_depth;
  g_test_global_mutex.unlock();
}

bool CheckRoundTrip(uint32_t address) {
  auto& buffer = get_jmp_buf_map()[address];
  if (reinterpret_cast<uintptr_t>(&buffer.value) & 15)
    return false;
  switch (ppc_setjmp(address)) {
    case 0:
      ppc_longjmp(address, 17);
    case 17:
      return true;
    default:
      return false;
  }
}

struct CleanupLog {
  std::vector<int>* order = nullptr;
  int id = 0;
};

void RecordCleanup(void* arg) {
  auto* entry = static_cast<CleanupLog*>(arg);
  entry->order->push_back(entry->id);
}

[[noreturn]] void InnerLockedLongjmp(uint32_t address, std::vector<int>& cleanup_order) {
  CleanupLog c1{&cleanup_order, 1};
  PPCJumpCleanupGuard g1(&RecordCleanup, &c1);
  TestEnterLock();
  CleanupLog c2{&cleanup_order, 2};
  PPCJumpCleanupGuard g2(&RecordCleanup, &c2);
  TestEnterLock();
  ppc_longjmp(address, 42);
}

bool CheckLockAndCleanupUnwind() {
  constexpr uint32_t kAddr0 = 0x20000u;
  constexpr uint32_t kAddr1 = 0x20004u;
  std::vector<int> cleanup_order;
  CleanupLog outer_log{&cleanup_order, 99};
  PPCJumpCleanupGuard outer_guard(&RecordCleanup, &outer_log);

  // Case 1: setjmp at lock depth 0 -> acquire 2 locks + 2 cleanups -> longjmp.
  volatile int jumped = 0;
  if (ppc_setjmp(kAddr0) == 0) {
    InnerLockedLongjmp(kAddr0, cleanup_order);
  } else {
    jumped = 1;
  }
  if (!jumped || g_test_lock_depth != 0)
    return false;
  if (cleanup_order.size() != 2 || cleanup_order[0] != 2 || cleanup_order[1] != 1)
    return false;
  // Another thread must be able to acquire the mutex immediately (no leaked lock!).
  bool other_acquired = false;
  std::thread probe([&] {
    if (g_test_global_mutex.try_lock()) {
      other_acquired = true;
      g_test_global_mutex.unlock();
    }
  });
  probe.join();
  if (!other_acquired)
    return false;

  // Case 2: setjmp while ALREADY holding depth 1 -> acquire 2 more locks -> longjmp restores depth 1.
  cleanup_order.clear();
  TestEnterLock();
  jumped = 0;
  if (ppc_setjmp(kAddr1) == 0) {
    InnerLockedLongjmp(kAddr1, cleanup_order);
  } else {
    jumped = 1;
  }
  if (!jumped || g_test_lock_depth != 1) {
    while (g_test_lock_depth > 0)
      TestLeaveLock();
    return false;
  }
  if (cleanup_order.size() != 2 || cleanup_order[0] != 2 || cleanup_order[1] != 1) {
    TestLeaveLock();
    return false;
  }
  TestLeaveLock();
  return g_test_lock_depth == 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::string output;
  if (argc == 3 && std::string_view(argv[1]) == "--output")
    output = argv[2];
  else if (argc != 1)
    return 2;
  std::atomic<uint32_t> completed = 0;
  std::array<std::thread, 4> workers;
  for (auto& worker : workers) {
    worker = std::thread([&] {
      // Growing and rehashing the map must preserve live native buffers.
      for (uint32_t i = 0; i < 1024; ++i) {
        if (CheckRoundTrip(0x1000 + i * 4))
          ++completed;
      }
      for (uint32_t i = 0; i < 1024; ++i) {
        if (CheckRoundTrip(0x1000 + i * 4))
          ++completed;
      }
    });
  }
  for (auto& worker : workers)
    worker.join();
  bool unwind_ok = CheckLockAndCleanupUnwind();
  bool passed = (completed == 8192) && unwind_ok;
  std::string report = "{\"passed\":" + std::string(passed ? "true" : "false") +
                       ",\"scope\":\"native guest jump context round trips and unwind\",\"threads\":4," +
                       "\"round_trips\":" + std::to_string(completed.load()) +
                       ",\"unwind_ok\":" + std::string(unwind_ok ? "true" : "false") + "}\n";
  std::fputs(report.c_str(), stdout);
  if (!output.empty()) {
    std::ofstream file(output);
    file << report;
    if (!file)
      return 2;
  }
  return passed ? 0 : 1;
}
