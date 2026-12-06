/*
 * spin_barrier.c – Aufgabe 5-B: centralized generation-based spin barrier (correctness argument and
 * memory-ordering argument: see spin_barrier.h). Only C11 atomics and busy waiting; no mutex, no
 * condition variable, no futex, no sleeping.
 */
#include "spin_barrier.h"

#include "spinlock.h" /* cpu_relax() */

#include <errno.h>

#ifdef SPIN_SEQCST
#define SB_ACQUIRE memory_order_seq_cst
#define SB_RELEASE memory_order_seq_cst
#define SB_ACQ_REL memory_order_seq_cst
#define SB_RELAXED memory_order_seq_cst
#else
#define SB_ACQUIRE memory_order_acquire
#define SB_RELEASE memory_order_release
#define SB_ACQ_REL memory_order_acq_rel
#define SB_RELAXED memory_order_relaxed
#endif

void spin_barrier_init(struct spin_barrier *b, int n)
{
    if (n < 1)
        die_pt("spin_barrier_init(n < 1)", EINVAL, __FILE__, __LINE__);
    /* Single-threaded: no other thread may use the barrier before init returns (pthread_create
     * afterwards provides the happens-before to the workers). */
    atomic_init(&b->count, 0);
    atomic_init(&b->generation, 0);
    b->n = n;
}

int spin_barrier_wait(struct spin_barrier *b)
{
    /* The round this thread arrives in (cannot end before our own fetch_add below). */
    const uint64_t my_gen = atomic_load_explicit(&b->generation, SB_ACQUIRE);

    /* Arrive. Release: publishes our writes before the barrier; acquire (for the last arriver):
     * sees the writes of everybody who arrived before. */
    if (atomic_fetch_add_explicit(&b->count, 1, SB_ACQ_REL) == b->n - 1) {
        /* Last arriver. 1. Reset count FIRST, so a fast thread that re-enters for the next round
         * (after it has seen the new generation) counts from 0. */
        atomic_store_explicit(&b->count, 0, SB_RELAXED);
        /* 2. Open the round. Release: publishes all writes of all threads (acquired above) and the
         * reset of count to every waiter that reads the new generation. */
        atomic_fetch_add_explicit(&b->generation, 1, SB_RELEASE);
        return SPIN_BARRIER_SERIAL_THREAD;
    }

    /* Busy wait (allowed in A5 only) on a read-only load: the generation line stays in our cache in
     * Shared state until the last arriver's increment invalidates it once. */
    while (atomic_load_explicit(&b->generation, SB_ACQUIRE) == my_gen)
        cpu_relax();
    return 0;
}

void spin_barrier_destroy(struct spin_barrier *b)
{
    (void)b; /* nothing to free; kept for symmetry with barrier_destroy */
}
