/*
 * spinlock.h – Aufgabe 5-A: test-and-test-and-set spinlock with C11 atomics.
 *
 * Shared data: `locked` (true while some thread is inside the critical section).
 * Invariant:   at most one thread has returned from spinlock_lock() without having called
 *              spinlock_unlock() yet, and exactly then locked == true.
 * Why it is correct (any interleaving):
 *   - Mutual exclusion: lock() leaves its loop only when atomic_exchange(&locked, true) returns false.
 *     The exchange is one atomic read-modify-write, and all RMWs on `locked` are totally ordered
 *     (modification order), so between two unlocks exactly one exchange can observe the value false.
 *   - Progress: while the owner runs, waiters only read; after the release store at least one
 *     waiter's next exchange succeeds (no fairness guarantee: starvation is possible in theory).
 * Memory ordering (A5):
 *   - unlock is a store with memory_order_release, the successful exchange in lock uses
 *     memory_order_acquire. The acquire-RMW reads the value written by the release store, so the
 *     unlock *synchronizes-with* the next lock: every write of the previous critical section
 *     happens-before every read in the next one.
 *   - The inner wait loop reads with memory_order_relaxed: it is only a hint ("looks free, try now");
 *     the ordering comes from the acquire exchange that follows. Spinning on a plain load keeps the
 *     cache line in Shared state locally, so waiters do not steal the line with RFOs on every try
 *     (that is the point of test-and-TEST-and-set).
 *   - Build with -DSPIN_SEQCST to use memory_order_seq_cst everywhere (simple, obviously correct
 *     baseline for comparison).
 * Restrictions (sheet): no mutex, no condition variable, no futex/atomic_wait – pure spinning.
 * `volatile` is not used for synchronization.
 */
#ifndef SPINLOCK_H
#define SPINLOCK_H

#include <stdatomic.h>

#include "common.h"

/* The lock occupies its own cache line (alignment 64 => sizeof == 64), so spinning on it does not
 * disturb neighbouring data. Note: malloc only guarantees 16 B alignment; place it statically, on the
 * stack, or inside a struct that is allocated with aligned_alloc. */
struct spinlock {
    _Alignas(CACHE_LINE) atomic_bool locked;
};

void spinlock_init(struct spinlock *l);
void spinlock_lock(struct spinlock *l);
void spinlock_unlock(struct spinlock *l);
void spinlock_destroy(struct spinlock *l);

/* Hint to the CPU that we are in a spin-wait loop (x86 PAUSE / ARM YIELD). */
static inline void cpu_relax(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
    __asm__ __volatile__("yield" ::: "memory");
#endif
}

#endif /* SPINLOCK_H */
