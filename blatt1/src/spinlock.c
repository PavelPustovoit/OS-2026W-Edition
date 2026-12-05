/*
 * spinlock.c – Aufgabe 5-A: test-and-test-and-set spinlock (see spinlock.h for the correctness
 * argument). Uses only C11 atomics; no mutex, no condition variable, no futex.
 */
#include "spinlock.h"

#ifdef SPIN_SEQCST
#define SPIN_ACQUIRE memory_order_seq_cst
#define SPIN_RELEASE memory_order_seq_cst
#define SPIN_RELAXED memory_order_seq_cst
#else
#define SPIN_ACQUIRE memory_order_acquire
#define SPIN_RELEASE memory_order_release
#define SPIN_RELAXED memory_order_relaxed
#endif

void spinlock_init(struct spinlock *l)
{
    atomic_init(&l->locked, false); /* no other thread may use the lock before init returns */
}

void spinlock_lock(struct spinlock *l)
{
    /* Test-and-set: one atomic RMW. Returns the old value; false means "we took it". */
    while (atomic_exchange_explicit(&l->locked, true, SPIN_ACQUIRE)) {
        /* Test: wait with plain loads until the lock looks free, then retry the RMW. */
        while (atomic_load_explicit(&l->locked, SPIN_RELAXED))
            cpu_relax();
    }
}

void spinlock_unlock(struct spinlock *l)
{
    /* Release: publishes all writes of the critical section to the next acquirer. */
    atomic_store_explicit(&l->locked, false, SPIN_RELEASE);
}

void spinlock_destroy(struct spinlock *l)
{
    (void)l; /* nothing to free; kept for symmetry with pthread_mutex_destroy */
}
