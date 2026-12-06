/*
 * spin_barrier.h – Aufgabe 5-B: reusable, centralized, generation-based barrier for a fixed number
 *                  n >= 1 of threads. Pure busy waiting with C11 atomics: no mutex, no condition
 *                  variable, no futex / atomic_wait, no sleeping. `volatile` is not used.
 *
 * Shared data (all atomic; n is constant after init):
 *   count       threads that have arrived in the CURRENT round (0..n-1 between rounds)
 *   generation  number of completed rounds; only grows (64 bit: no wrap-around in practice, and it is
 *               only compared with ==, so even a wrap would not matter)
 *
 * Algorithm:
 *   my_gen = load(generation, acquire)
 *   if (fetch_add(count, 1, acq_rel) == n-1) {          // last arriver of this round
 *       store(count, 0, relaxed)                         // 1. reset for the next round ...
 *       fetch_add(generation, 1, release)                // 2. ... THEN open the round (publish)
 *       return SPIN_BARRIER_SERIAL_THREAD
 *   }
 *   while (load(generation, acquire) == my_gen) cpu_relax();   // spin on a read-only load
 *   return 0
 *
 * Invariant (between two operations of the round):
 *   I1  0 <= count < n, and count = number of threads whose fetch_add belongs to round `generation`
 *   I2  every thread spinning in round r has my_gen == r, and generation is r until the n-th arriver
 *       of round r increments it (only the last arriver writes generation, exactly once per round)
 *
 * Why it is correct (any interleaving):
 *   - my_gen is the current round: a thread's load of generation sees at least the value it observed
 *     when it left its previous wait (coherence), and generation cannot advance further without this
 *     thread's own arrival in the current round. So my_gen == current round, and the round cannot end
 *     between the load and the thread's fetch_add.
 *   - Exactly one last arriver: fetch_add is an atomic RMW, the n RMWs of a round return 0..n-1, each
 *     exactly once; only the one that returns n-1 resets and publishes.
 *   - Nobody leaves early: a waiter leaves only when generation != my_gen, i.e. after the n-th arriver
 *     of its round has incremented generation, which happens after all n fetch_adds of that round.
 *   - Everybody leaves: after the increment generation never returns to my_gen, so every spinner's
 *     next load (coherence: it eventually sees the new value) ends its loop. No wake-up can be lost,
 *     because nobody sleeps; the condition is re-checked on every iteration.
 *   - Reuse (fast re-entry): count is reset to 0 BEFORE generation is incremented. A thread that sees
 *     the new generation (acquire) therefore also sees count == 0 (it happens-before), so its fetch_add
 *     for the next round starts at 0. If the order were reversed, a fast thread could add 1 to the old
 *     value n before the reset, and the reset would then erase its arrival -> the next round never
 *     completes (deadlock). Slow spinners of round r compare with their own my_gen == r, so fast
 *     threads of round r+1 cannot confuse them.
 *   - n == 1: the only thread is always the last arriver and never spins.
 *
 * Memory ordering (A5):
 *   - Every thread's writes before the barrier are sequenced before its fetch_add on count (release
 *     part of acq_rel). All RMWs of one round on count form one release sequence (only RMWs touch count
 *     between two resets), so the last arriver's fetch_add (acquire part) synchronizes-with the
 *     fetch_add of every earlier arriver of the round: it sees all their writes.
 *   - The last arriver then increments generation with release; each waiter's acquire load that reads
 *     the new value synchronizes-with that increment. By transitivity, every write made by ANY thread
 *     before the barrier happens-before every read made by ANY thread after it. The grid relies on
 *     exactly this for the dst rows (barrier #1) and for `cur` (barrier #2), like with the mutex barrier.
 *   - The reset store of count may be relaxed: it is sequenced before the release increment, so it is
 *     visible to everybody who acquired the new generation (see "Reuse").
 *   - The first load of generation uses acquire as in PLAN §6 (relaxed would also be enough for the
 *     comparison, acquire costs nothing on x86).
 *   - Build with -DSPIN_SEQCST: memory_order_seq_cst everywhere (simple, obviously correct baseline;
 *     shared with spinlock.c).
 *
 * Cache lines: count (written by every arriver) and generation (read by every spinner) live on
 * separate 64 B lines. Spinners keep the generation line in Shared state and only miss once per round,
 * when the last arriver's increment invalidates it, instead of being disturbed by every fetch_add on
 * count. n is read-only and sits on the generation line (also read-mostly).
 *
 * Restrictions (sheet, A5): busy waiting is allowed here only. cpu_relax() (x86 PAUSE / ARM YIELD) is
 * a CPU hint, not a synchronization primitive and not a sleep. No sched_yield: a waiter really burns
 * its CPU, which is the effect E5 measures (spinning on a preempted thread when T > CPUs).
 */
#ifndef SPIN_BARRIER_H
#define SPIN_BARRIER_H

#include <stdatomic.h>
#include <stdint.h>

#include "common.h"

/* Returned by spin_barrier_wait to exactly one thread per round (the last arriver), 0 to all others. */
#define SPIN_BARRIER_SERIAL_THREAD 1

/* sizeof == 128 (two cache lines). Alignment 64: place it statically, on the stack or inside a struct
 * on the stack (the compiler aligns those); plain malloc only guarantees 16 B. */
struct spin_barrier {
    _Alignas(CACHE_LINE) atomic_int count;            /* line 1: arrivals in the current round */
    _Alignas(CACHE_LINE) _Atomic uint64_t generation; /* line 2: completed rounds (spinners read it) */
    int n;                                            /* constant after init; read-only, on line 2 */
};

void spin_barrier_init(struct spin_barrier *b, int n); /* n >= 1, otherwise the program aborts (exit 1) */
int spin_barrier_wait(struct spin_barrier *b);         /* SPIN_BARRIER_SERIAL_THREAD once per round, else 0 */
void spin_barrier_destroy(struct spin_barrier *b);     /* no thread may be inside spin_barrier_wait */

#endif /* SPIN_BARRIER_H */
