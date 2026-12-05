/*
 * common.h – helpers shared by all programs of Übungsblatt 1.
 *
 *  - CHECK_PT(call): every pthread_* call returns 0 or an error number; on error we print
 *    file:line, the call text and strerror(rc) and abort the program (exit code 1).
 *  - xmalloc / xcalloc / xrealloc / xaligned_alloc: allocation that never returns NULL (aborts with a message instead).
 *  - now_wall() / now_cpu(): CLOCK_MONOTONIC wall time and CLOCK_PROCESS_CPUTIME_ID CPU time in s.
 *  - parse_long / parse_double: strict option parsing (whole string, range checked).
 *  - start_gate: a one-shot start gate (mutex + 2 condition variables) so that all worker threads
 *    are created and parked *before* the clocks of the timed region are read.
 *  - simulate_work_ns: nanosleep, used ONLY to simulate work / different speeds, never to order threads.
 *  - rng_*: small per-thread PRNG (xorshift64*), each thread owns its state, so no sharing.
 *
 * This file contains no atomics and no busy waiting (allowed only in Aufgabe 5).
 */
#ifndef COMMON_H
#define COMMON_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Size of a cache line on x86-64 / most ARM cores; used to pad hot shared data. */
#define CACHE_LINE 64

/* Exit codes of every program (PLAN §4). */
#define EXIT_OK           0 /* all built-in checks passed */
#define EXIT_CHECK_FAILED 1 /* a correctness check failed (or deadlock detected) */
#define EXIT_USAGE        2 /* bad command line */

_Noreturn void die_pt(const char *call, int rc, const char *file, int line);
_Noreturn void die_errno(const char *what, const char *file, int line);

/* Wrap EVERY pthread call: pthread functions return an error number instead of setting errno. */
#define CHECK_PT(call)                                                  \
    do {                                                                \
        int check_pt_rc_ = (call);                                      \
        if (check_pt_rc_ != 0)                                          \
            die_pt(#call, check_pt_rc_, __FILE__, __LINE__);            \
    } while (0)

void *xmalloc_at(size_t size, const char *file, int line);
void *xcalloc_at(size_t nmemb, size_t size, const char *file, int line);
void *xrealloc_at(void *ptr, size_t size, const char *file, int line);
#define xmalloc(size)        xmalloc_at((size), __FILE__, __LINE__)
#define xcalloc(nmemb, size) xcalloc_at((nmemb), (size), __FILE__, __LINE__)
#define xrealloc(ptr, size)  xrealloc_at((ptr), (size), __FILE__, __LINE__)
/* Aligned allocation (C11 aligned_alloc) of nmemb * size bytes, e.g. cache-line aligned arrays.
 * align must be a power of two; the byte count is rounded up to a multiple of align. Free with free(). */
void *xaligned_alloc_at(size_t align, size_t nmemb, size_t size, const char *file, int line);
#define xaligned_alloc(align, nmemb, size) xaligned_alloc_at((align), (nmemb), (size), __FILE__, __LINE__)

/* Clocks in seconds. */
double now_wall(void); /* CLOCK_MONOTONIC */
double now_cpu(void);  /* CLOCK_PROCESS_CPUTIME_ID (all threads of the process) */

/* Parse the whole string s as a number in [min, max]. Returns false on any error. */
bool parse_long(const char *s, long min, long max, long *out);
bool parse_double(const char *s, double min, double max, double *out);

/* Number of logical CPUs that are online. */
long nproc_online(void);

/* Simulate work of `ns` nanoseconds with nanosleep. WORK SIMULATION ONLY – never used to order threads. */
void simulate_work_ns(long ns);

/* Per-thread PRNG (xorshift64*). The state is owned by exactly one thread. */
uint64_t rng_seed_for_thread(uint64_t base_seed, int tid);
uint64_t rng_next(uint64_t *state);
uint64_t rng_below(uint64_t *state, uint64_t bound); /* uniform-ish in [0, bound), bound > 0 */

/*
 * start_gate – one-shot start gate for the timed region.
 *
 * Shared data: ready (number of parked workers), open (gate released).
 *   Both are read and written only while holding m.
 * Invariant: 0 <= ready <= expected; open changes once, from false to true.
 * Protocol:
 *   worker: gate_wait()        -> ready++, wake main if ready == expected, then
 *                                 while (!open) wait(opened)
 *   main:   gate_await_ready() -> while (ready < expected) wait(all_ready)
 *           <read clocks>
 *           gate_open()        -> open = true; broadcast(opened)
 * Why correct: both predicates are checked in while loops under m, and every change of a predicate
 * happens under m followed by signal/broadcast on the matching condition variable, so no wake-up can be
 * lost and spurious wake-ups are harmless. Two separate condition variables mean a signal meant for
 * main can never be consumed by a worker.
 */
struct start_gate {
    pthread_mutex_t m;
    pthread_cond_t all_ready; /* main waits here until ready == expected */
    pthread_cond_t opened;    /* workers wait here until open == true */
    int expected;
    int ready;
    bool open;
};

void gate_init(struct start_gate *g, int expected);
void gate_wait(struct start_gate *g);        /* called by each worker */
void gate_await_ready(struct start_gate *g); /* called by main */
void gate_open(struct start_gate *g);        /* called by main */
void gate_destroy(struct start_gate *g);

#endif /* COMMON_H */
