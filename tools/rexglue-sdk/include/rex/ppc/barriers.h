#pragma once

#include <atomic>

// PowerPC memory barriers in recompiled code.
// - sync (hwsync): full sequential-consistency hardware barrier, including
//   Store-Load ordering (x86-TSO allows Store-Load reordering without a fence).
// - lwsync: acquire-release ordering (compiler barrier on x86-TSO, hardware
//   barrier on ARM64).
// - eieio: storage/MMIO ordering barrier.
#define REX_PPC_SYNC() std::atomic_thread_fence(std::memory_order_seq_cst)
#define REX_PPC_LWSYNC() std::atomic_thread_fence(std::memory_order_acq_rel)
#define REX_PPC_EIEIO() std::atomic_thread_fence(std::memory_order_seq_cst)
