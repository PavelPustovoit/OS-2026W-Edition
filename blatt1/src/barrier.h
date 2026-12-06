/*
 * barrier.h – Aufgabe 4-A: reusable barrier for a fixed number n >= 1 of threads,
 *             built from ONE mutex and ONE condition variable (no atomics, no busy waiting).
 *
 * Shared data (every access holds m; init/destroy run single-threaded):
 *   n           number of participating threads (constant after init)
 *   count       threads that have arrived in the CURRENT round (generation)
 *   generation  number of completed rounds; only grows (unsigned: wrap-around is defined, and it is
 *               only ever compared with ==, so it does not matter)
 *
 * Invariant (whenever m is free):
 *   I1  0 <= count < n
 *   I2  the threads blocked in barrier_wait are exactly the `count` threads that arrived in round
 *       `generation`; each of them saved my_gen == generation on arrival
 *   I3  generation increases by exactly 1 per round, and only the last arriver of a round changes it
 *
 * Algorithm:
 *   lock m; my_gen = generation;
 *   if (++count == n) { count = 0; generation++; broadcast(cv); ret = BARRIER_SERIAL_THREAD; }
 *   else              { while (my_gen == generation) wait(cv, m); ret = 0; }
 *   unlock m; return ret;
 *
 * Why it is correct (any interleaving):
 *   - Nobody leaves early: a thread leaves only when it is the n-th arriver of its round, or when
 *     generation != my_gen, i.e. after the n-th arriver of its round has bumped the generation
 *     (I3). Both mean all n threads have arrived in this round.
 *   - Everybody leaves: the last arriver bumps generation and BROADCASTS while holding m. Every waiter
 *     of the round either already waits on cv (it was blocked before the broadcast, because
 *     pthread_cond_wait releases m atomically with blocking -> no lost wake-up) and is woken, or has
 *     not yet re-checked the predicate and will find it true. broadcast, not signal: all n-1 waiters
 *     must wake, a single signal would wake only one of them.
 *   - Separation of rounds (reuse): the last arriver resets count to 0 BEFORE anybody can leave (it
 *     holds m). A fast thread that leaves round r and immediately calls barrier_wait again therefore
 *     counts in the fresh round r+1 and saves my_gen = r+1. Slow waiters of round r compare against
 *     their own my_gen = r, which differs from generation (now r+1) forever, so they still leave even
 *     if they wake up only after fast threads re-entered. Without the generation counter a waiter
 *     could not tell "my round is over" from "the next round has started", e.g. a predicate
 *     `while (count < n)` would see count reset to 0 (or already incremented by a fast thread) and
 *     sleep forever (deadlock) or let a thread pass in the wrong round.
 *   - Spurious and stolen wake-ups: the predicate is re-checked in a `while` loop under m, so a
 *     wake-up without a generation change just leads to another wait.
 *   - n == 1: the only thread is always the last arriver; it never waits.
 *
 * Memory ordering: every thread locks and unlocks m in barrier_wait. All writes a thread made before
 * calling barrier_wait happen-before its unlock of m; the last arriver's lock of m comes after all
 * those unlocks, and every waiter re-acquires m after the last arriver's unlock (it can only leave
 * after the generation changed). Hence all writes before the barrier (in every thread) happen-before
 * every read after the barrier (in every thread). The grid relies on exactly this (A4-B). The spin
 * barrier of A5 (spin_barrier.h) gives the same guarantee with release/acquire atomics.
 */
#ifndef BARRIER_H
#define BARRIER_H

#include <pthread.h>

/* Returned by barrier_wait to exactly one thread per round (the last arriver), 0 to all others.
 * Same idea as PTHREAD_BARRIER_SERIAL_THREAD (which we must not use). */
#define BARRIER_SERIAL_THREAD 1

struct barrier {
    pthread_mutex_t m;
    pthread_cond_t cv;          /* waiters of the current round; predicate: generation != my_gen */
    int n;                      /* constant after init */
    int count;                  /* protected by m */
    unsigned long generation;   /* protected by m */
};

void barrier_init(struct barrier *b, int n); /* n >= 1, otherwise the program aborts (exit 1) */
int barrier_wait(struct barrier *b);         /* BARRIER_SERIAL_THREAD for one thread per round, else 0 */
void barrier_destroy(struct barrier *b);     /* no thread may be inside barrier_wait */

#endif /* BARRIER_H */
