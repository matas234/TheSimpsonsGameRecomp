#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

#include <rex/ppc/barriers.h>
#include <rex/ppc/context.h>

TEST_CASE("T3 litmus: Store Buffering (SB) with REX_PPC_SYNC forbids r1==0 && r2==0",
          "[unit][ppc][litmus]") {
  constexpr int kIterations = 200000;

  alignas(64) std::atomic<int> x{0};
  alignas(64) std::atomic<int> y{0};
  alignas(64) std::atomic<int> start{0};
  alignas(64) std::atomic<int> done{0};

  int r1 = 0;
  int r2 = 0;
  int forbidden = 0;
  int both_seen = 0;
  int one_zero = 0;

  std::thread t1([&]() {
    for (int iter = 1; iter <= kIterations; ++iter) {
      while (start.load(std::memory_order_acquire) != iter) {
      }
      x.store(1, std::memory_order_relaxed);
      REX_PPC_SYNC();
      r1 = y.load(std::memory_order_relaxed);
      done.fetch_add(1, std::memory_order_release);
    }
  });

  std::thread t2([&]() {
    for (int iter = 1; iter <= kIterations; ++iter) {
      while (start.load(std::memory_order_acquire) != iter) {
      }
      y.store(1, std::memory_order_relaxed);
      REX_PPC_SYNC();
      r2 = x.load(std::memory_order_relaxed);
      done.fetch_add(1, std::memory_order_release);
    }
  });

  for (int iter = 1; iter <= kIterations; ++iter) {
    x.store(0, std::memory_order_relaxed);
    y.store(0, std::memory_order_relaxed);
    done.store(0, std::memory_order_relaxed);
    start.store(iter, std::memory_order_release);
    while (done.load(std::memory_order_acquire) != 2) {
    }
    if (r1 == 0 && r2 == 0) {
      ++forbidden;
    } else if (r1 == 1 && r2 == 1) {
      ++both_seen;
    } else {
      ++one_zero;
    }
  }

  t1.join();
  t2.join();

  INFO("observed allowed outcomes: both_seen=" << both_seen << " one_zero=" << one_zero);
  REQUIRE(forbidden == 0);
}

TEST_CASE("T3 litmus: Message Passing (MP) with REX_PPC_LWSYNC forbids stale payload",
          "[unit][ppc][litmus]") {
  constexpr int kIterations = 200000;

  alignas(64) std::atomic<int> data{0};
  alignas(64) std::atomic<int> flag{0};
  alignas(64) std::atomic<int> start{0};
  alignas(64) std::atomic<int> done{0};

  int observed_flag = 0;
  int observed_data = 0;
  int forbidden = 0;

  std::thread producer([&]() {
    for (int iter = 1; iter <= kIterations; ++iter) {
      while (start.load(std::memory_order_acquire) != iter) {
      }
      data.store(iter, std::memory_order_relaxed);
      REX_PPC_LWSYNC();
      flag.store(1, std::memory_order_relaxed);
      done.fetch_add(1, std::memory_order_release);
    }
  });

  std::thread consumer([&]() {
    for (int iter = 1; iter <= kIterations; ++iter) {
      while (start.load(std::memory_order_acquire) != iter) {
      }
      observed_flag = flag.load(std::memory_order_relaxed);
      REX_PPC_LWSYNC();
      observed_data = data.load(std::memory_order_relaxed);
      done.fetch_add(1, std::memory_order_release);
    }
  });

  for (int iter = 1; iter <= kIterations; ++iter) {
    data.store(0, std::memory_order_relaxed);
    flag.store(0, std::memory_order_relaxed);
    done.store(0, std::memory_order_relaxed);
    start.store(iter, std::memory_order_release);
    while (done.load(std::memory_order_acquire) != 2) {
    }
    if (observed_flag == 1 && observed_data != iter) {
      ++forbidden;
    }
  }

  producer.join();
  consumer.join();

  REQUIRE(forbidden == 0);
}

TEST_CASE("T3 litmus: contended atomic_ref lwarx/stwcx loop produces exact total",
          "[unit][ppc][litmus]") {
  constexpr int kThreads = 4;
  constexpr int kPerThread = 50000;

  alignas(64) uint32_t guest_word = 0;  // big-endian guest counter
  std::vector<std::thread> threads;
  threads.reserve(kThreads);

  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&]() {
      for (int i = 0; i < kPerThread; ++i) {
        for (;;) {
          uint32_t expected_be =
              std::atomic_ref<uint32_t>(guest_word).load(std::memory_order_acquire);
          uint32_t next_be = __builtin_bswap32(__builtin_bswap32(expected_be) + 1);
          if (std::atomic_ref<uint32_t>(guest_word)
                  .compare_exchange_strong(expected_be, next_be, std::memory_order_acq_rel,
                                           std::memory_order_acquire)) {
            break;
          }
        }
      }
    });
  }

  for (auto& th : threads) {
    th.join();
  }

  REQUIRE(__builtin_bswap32(guest_word) == static_cast<uint32_t>(kThreads * kPerThread));
}

TEST_CASE("FPSCRPlatform HostToGuest and GuestToHost are exact inverses for all 4 modes",
          "[unit][ppc][fpscr]") {
  using Platform = rex::platform::FPSCRPlatform;
  for (uint32_t guest_mode = 0; guest_mode < 4; ++guest_mode) {
    size_t host_bits = Platform::GuestToHost[guest_mode];
    size_t host_idx = (host_bits & Platform::RoundMaskVal) >> Platform::RoundShift;
    REQUIRE(rex::ppc::FPSCRRegister::HostToGuest[host_idx] == guest_mode);
  }
}
