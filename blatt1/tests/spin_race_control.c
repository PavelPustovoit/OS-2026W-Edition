/*
 * spin_race_control.c – NEGATIVE / POSITIVE CONTROL for tests/run_sanitizers.sh (A5; not part of the
 * submission programs, never timed, never part of `make`).
 *
 * TSan models C11 atomics, so it is the tool of record for the spin primitives (Helgrind/DRD do not
 * understand C11 atomics and report false positives there). This program shows that TSan's silence on
 * `counter --variant spin`, `barrier_test --barrier spin` and `grid --barrier spin` is meaningful: the
 * same harness with a BROKEN copy of the primitive (every memory order relaxed -> no happens-before)
 * must be reported, and with the real primitive it must stay clean.
 *
 *   spin_race_control barrier-real     real spin_barrier.c         -> TSan must be silent
 *   spin_race_control barrier-relaxed  INTENDED RACE: relaxed copy -> TSan must report a data race
 *   spin_race_control lock-real        real spinlock.c             -> TSan must be silent
 *   spin_race_control lock-relaxed     INTENDED RACE: relaxed copy -> TSan must report a data race
 *
 * Barrier harness: per round every thread writes its own plain slot data[t], waits, reads its
 * neighbour's slot (and checks it), waits again. Lock harness: T threads increment a plain counter
 * inside the lock. The relaxed copies are still atomic (no torn values, and on x86 they even work in
 * practice), but they create no happens-before, so the plain data accesses are data races (UB in C11).
 * Exit code: 0 if the values were as expected, 1 otherwise (informational; the race verdict is TSan's).
 */
#include "../src/common.h"
#include "../src/spin_barrier.h"
#include "../src/spinlock.h"

#include <stdio.h>
#include <string.h>

#define T      4
#define ROUNDS 2000
#define INCS   2000

/* ---- broken copies: identical algorithms, but memory_order_relaxed everywhere (INTENDED RACE) ---- */
struct relaxed_barrier {
    _Alignas(CACHE_LINE) atomic_int count;
    _Alignas(CACHE_LINE) _Atomic uint64_t generation;
    int n;
};

static void relaxed_barrier_wait(struct relaxed_barrier *b)
{
    const uint64_t my_gen = atomic_load_explicit(&b->generation, memory_order_relaxed);
    if (atomic_fetch_add_explicit(&b->count, 1, memory_order_relaxed) == b->n - 1) {
        atomic_store_explicit(&b->count, 0, memory_order_relaxed);
        atomic_fetch_add_explicit(&b->generation, 1, memory_order_relaxed); /* BUG: no release */
        return;
    }
    while (atomic_load_explicit(&b->generation, memory_order_relaxed) == my_gen) /* BUG: no acquire */
        cpu_relax();
}

static atomic_bool g_relaxed_lock;
static void relaxed_lock(void)
{
    while (atomic_exchange_explicit(&g_relaxed_lock, true, memory_order_relaxed)) /* BUG: no acquire */
        while (atomic_load_explicit(&g_relaxed_lock, memory_order_relaxed))
            cpu_relax();
}
static void relaxed_unlock(void)
{
    atomic_store_explicit(&g_relaxed_lock, false, memory_order_relaxed); /* BUG: no release */
}

/* ---- harness ---- */
static bool g_real;
static struct spin_barrier g_bar;
static struct relaxed_barrier g_rbar;
static struct spinlock g_lock;
static long g_data[T]; /* plain, handed over through the barrier */
static long g_counter; /* plain, protected by the lock */
static long g_bad[T];  /* own slot per thread, read by main after join */

static void bwait(void)
{
    if (g_real)
        (void)spin_barrier_wait(&g_bar);
    else
        relaxed_barrier_wait(&g_rbar);
}

static void *barrier_worker(void *arg)
{
    const int t = (int)(intptr_t)arg;
    for (long r = 0; r < ROUNDS; r++) {
        g_data[t] = r * T + t; /* plain write */
        bwait();
        if (g_data[(t + 1) % T] != r * T + (t + 1) % T) /* plain read of the neighbour's slot */
            g_bad[t]++;
        bwait();
    }
    return NULL;
}

static void *lock_worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < INCS; i++) {
        if (g_real) {
            spinlock_lock(&g_lock);
            g_counter++;
            spinlock_unlock(&g_lock);
        } else {
            relaxed_lock();
            g_counter++;
            relaxed_unlock();
        }
    }
    return NULL;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    const bool barrier = strncmp(mode, "barrier-", 8) == 0, lock = strncmp(mode, "lock-", 5) == 0;
    g_real = strcmp(mode, "barrier-real") == 0 || strcmp(mode, "lock-real") == 0;
    if ((!barrier && !lock) || (!g_real && strcmp(mode, "barrier-relaxed") != 0 && strcmp(mode, "lock-relaxed") != 0)) {
        fprintf(stderr, "usage: %s barrier-real|barrier-relaxed|lock-real|lock-relaxed\n", argv[0]);
        return EXIT_USAGE;
    }
    spin_barrier_init(&g_bar, T);
    atomic_init(&g_rbar.count, 0);
    atomic_init(&g_rbar.generation, 0);
    g_rbar.n = T;
    spinlock_init(&g_lock);
    atomic_init(&g_relaxed_lock, false);

    pthread_t tids[T];
    for (int t = 0; t < T; t++)
        CHECK_PT(pthread_create(&tids[t], NULL, barrier ? barrier_worker : lock_worker, (void *)(intptr_t)t));
    for (int t = 0; t < T; t++)
        CHECK_PT(pthread_join(tids[t], NULL));

    long bad = 0;
    for (int t = 0; t < T; t++)
        bad += g_bad[t];
    if (lock && g_counter != (long)T * INCS)
        bad++;
    printf("spin_race_control %s: bad=%ld counter=%ld\n", mode, bad, g_counter);
    spin_barrier_destroy(&g_bar);
    spinlock_destroy(&g_lock);
    return bad == 0 ? EXIT_OK : EXIT_CHECK_FAILED;
}
