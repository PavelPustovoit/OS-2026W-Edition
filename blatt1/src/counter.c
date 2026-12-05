/*
 * counter.c – Aufgabe 1 (shared counter) and driver for Aufgabe 5-A (spinlock).
 *
 * T threads each increment a shared counter N times. Expected result: T * N.
 *
 * Variants (--variant):
 *   race  – `racy_counter++` with NO synchronization. INTENDED DATA RACE (demo only): undefined
 *           behaviour in C11, lost updates are expected. The counter is `volatile` only so that -O2
 *           cannot collapse the loop into a single `+= N` (which would hide the lost updates);
 *           volatile gives NO atomicity and NO ordering. A correct-looking result proves nothing.
 *           Excluded from TSan pass criteria and from timing comparisons. Never fails (exit 0).
 *   mutex – pthread_mutex_lock / counter++ / unlock on every increment.
 *   local – each thread counts in a private local variable and adds it ONCE to the shared counter
 *           while holding the mutex (one lock acquisition per thread instead of N). An empty asm
 *           statement keeps one real add per iteration (otherwise -O2 folds the loop to `local = n`
 *           and the timing would measure no work at all); it does not synchronize anything.
 *   spin  – like mutex, but with the C11-atomics spinlock of Aufgabe 5 (spinlock.c).
 *
 * Shared data:
 *   counter       – protected by `lock` (mutex/local) or by `spin` (spin). Never accessed otherwise
 *                   while workers run; main reads it only after pthread_join of all workers.
 *   racy_counter  – deliberately unprotected (race variant only).
 *   gate          – start gate, protected by its own mutex (see common.h).
 * Invariant (correct variants): counter == sum of the increments of all completed critical sections.
 *   Each `counter++` (or `counter += local`) is a read-modify-write executed while holding the lock,
 *   so no two of them overlap: none can read a stale value and overwrite another thread's update.
 * Why it is correct (any interleaving): mutual exclusion serializes all RMWs on counter; unlock
 *   happens-before the next lock of the same lock (mutex semantics / release-acquire for the
 *   spinlock), so each critical section sees the value written by the previous one. After all
 *   pthread_join calls, every worker's last write happens-before main's read, hence main reads
 *   exactly T*N. For `local`, the private variable is never shared; only the single merge touches
 *   counter, under the mutex.
 * False sharing: the hot shared variables (counter, racy_counter, the spinlock) each live on their
 *   own 64 B cache line; `local` keeps its per-thread count in a register/stack variable, not in a
 *   shared per-thread array, so the hot loop writes no shared cache line at all.
 * Memory ordering (A5, spin variant): see spinlock.h (acquire exchange / release store).
 *
 * Timing: threads are created first and park at a start gate. Wall + CPU clocks are read right
 * before the gate is opened and right after the last pthread_join. Verification and all output
 * happen after the timed region.
 */
#include "common.h"
#include "spinlock.h"

#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum variant { V_RACE, V_MUTEX, V_LOCAL, V_SPIN };
static const char *const variant_names[] = { "race", "mutex", "local", "spin" };

#define MAX_THREADS 4096L
#define MAX_N       1000000000000L /* 1e12; with MAX_THREADS the product still fits in a long */

struct config {
    enum variant variant;
    int threads;
    long n;
    int reps;
    bool csv;
};

/* All data shared by the workers of one repetition. Hot fields on separate cache lines. */
struct counter_state {
    _Alignas(CACHE_LINE) long counter;          /* protected by lock or spin */
    _Alignas(CACHE_LINE) volatile long racy_counter; /* INTENDED DATA RACE (race variant only) */
    _Alignas(CACHE_LINE) pthread_mutex_t lock;  /* protects counter (mutex, local) */
    struct spinlock spin;                       /* protects counter (spin); own cache line */
    struct start_gate gate;
    enum variant variant;                       /* read-only while workers run */
    long n;                                     /* read-only while workers run */
};

static void *worker(void *arg)
{
    struct counter_state *s = arg;
    const long n = s->n;

    gate_wait(&s->gate); /* park until main has read the start clocks */

    switch (s->variant) {
    case V_RACE:
        /* INTENDED DATA RACE: load, add, store are separate steps; concurrent increments get lost. */
        for (long i = 0; i < n; i++)
            s->racy_counter++;
        break;

    case V_MUTEX:
        for (long i = 0; i < n; i++) {
            CHECK_PT(pthread_mutex_lock(&s->lock));
            s->counter++; /* critical section: only the lock holder touches counter */
            CHECK_PT(pthread_mutex_unlock(&s->lock));
        }
        break;

    case V_LOCAL: {
        long local = 0; /* private to this thread: no synchronization needed */
        for (long i = 0; i < n; i++) {
            local++;
            /* Empty asm = OPTIMIZATION BARRIER ONLY, not synchronization: it tells gcc that `local`
             * (kept in a register) may have changed, so -O2 cannot fold the loop into `local = n`.
             * Result: one real add per iteration, as in the other variants, but on private data
             * only. It emits no instruction, no fence and touches no shared memory. */
            __asm__ __volatile__("" : "+r"(local));
        }
        CHECK_PT(pthread_mutex_lock(&s->lock));
        s->counter += local; /* the one and only shared access of this thread */
        CHECK_PT(pthread_mutex_unlock(&s->lock));
        break;
    }

    case V_SPIN:
        for (long i = 0; i < n; i++) {
            spinlock_lock(&s->spin);
            s->counter++; /* critical section, ordered by acquire/release of the spinlock */
            spinlock_unlock(&s->spin);
        }
        break;
    }
    return NULL;
}

struct result {
    long actual;
    double wall_s;
    double cpu_s;
};

/* One timed repetition: create threads, open the gate, join, read the counter. */
static void run_once(const struct config *cfg, struct result *res)
{
    struct counter_state s; /* on main's stack: honours the 64 B alignment */
    s.counter = 0;
    s.racy_counter = 0;
    s.variant = cfg->variant;
    s.n = cfg->n;
    CHECK_PT(pthread_mutex_init(&s.lock, NULL));
    spinlock_init(&s.spin);
    gate_init(&s.gate, cfg->threads);

    pthread_t *tids = xmalloc((size_t)cfg->threads * sizeof *tids);
    for (int t = 0; t < cfg->threads; t++)
        CHECK_PT(pthread_create(&tids[t], NULL, worker, &s));

    gate_await_ready(&s.gate); /* all workers exist and are parked */

    /* ---- timed region begins ---- */
    double w0 = now_wall();
    double c0 = now_cpu();
    gate_open(&s.gate);
    for (int t = 0; t < cfg->threads; t++)
        CHECK_PT(pthread_join(tids[t], NULL));
    double w1 = now_wall();
    double c1 = now_cpu();
    /* ---- timed region ends ---- */

    /* All workers are joined: their writes happen-before these reads. */
    res->actual = (cfg->variant == V_RACE) ? s.racy_counter : s.counter;
    res->wall_s = w1 - w0;
    res->cpu_s = c1 - c0;

    free(tids);
    gate_destroy(&s.gate);
    spinlock_destroy(&s.spin);
    CHECK_PT(pthread_mutex_destroy(&s.lock));
}

static void usage(FILE *out, const char *prog)
{
    fprintf(out,
            "Usage: %s [options]\n"
            "Aufgabe 1 / 5-A: T threads increment a shared counter N times each (expected T*N).\n"
            "\n"
            "  --variant V   race | mutex | local | spin   (default: mutex)\n"
            "                race = INTENDED data race (demo; reports lost updates, never fails)\n"
            "  --threads T   number of threads, 1..%ld      (default: 4)\n"
            "  --n N         increments per thread, 1..1e12 (default: 1000000)\n"
            "  --reps R      timed repetitions, prints R lines (default: 1)\n"
            "  --csv         print only CSV lines: prog,variant,threads,param1,param2,param3,rep,wall_s,cpu_s,ok\n"
            "  --help        show this help\n"
            "\n"
            "Exit codes: 0 = all checks passed (race: always 0), 1 = check failed, 2 = usage error.\n",
            prog, MAX_THREADS);
}

/* Returns EXIT_OK, or EXIT_USAGE after printing a message. */
static int parse_args(int argc, char **argv, struct config *cfg)
{
    static const struct option opts[] = {
        { "variant", required_argument, NULL, 'v' },
        { "threads", required_argument, NULL, 't' },
        { "n",       required_argument, NULL, 'n' },
        { "reps",    required_argument, NULL, 'r' },
        { "csv",     no_argument,       NULL, 'c' },
        { "help",    no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    long v;
    int c;
    *cfg = (struct config){ .variant = V_MUTEX, .threads = 4, .n = 1000000, .reps = 1, .csv = false };

    opterr = 0; /* we print our own messages */
    while ((c = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        switch (c) {
        case 'v': {
            bool found = false;
            for (int i = 0; i < (int)(sizeof variant_names / sizeof variant_names[0]); i++) {
                if (strcmp(optarg, variant_names[i]) == 0) {
                    cfg->variant = (enum variant)i;
                    found = true;
                }
            }
            if (!found) {
                fprintf(stderr, "error: unknown variant '%s'\n", optarg);
                return EXIT_USAGE;
            }
            break;
        }
        case 't':
            if (!parse_long(optarg, 1, MAX_THREADS, &v)) {
                fprintf(stderr, "error: --threads must be in 1..%ld\n", MAX_THREADS);
                return EXIT_USAGE;
            }
            cfg->threads = (int)v;
            break;
        case 'n':
            if (!parse_long(optarg, 1, MAX_N, &v)) {
                fprintf(stderr, "error: --n must be in 1..%ld\n", MAX_N);
                return EXIT_USAGE;
            }
            cfg->n = v;
            break;
        case 'r':
            if (!parse_long(optarg, 1, 1000000, &v)) {
                fprintf(stderr, "error: --reps must be in 1..1000000\n");
                return EXIT_USAGE;
            }
            cfg->reps = (int)v;
            break;
        case 'c':
            cfg->csv = true;
            break;
        case 'h':
            usage(stdout, argv[0]);
            exit(EXIT_OK);
        default:
            fprintf(stderr, "error: unknown option or missing argument: %s\n", argv[optind - 1]);
            usage(stderr, argv[0]);
            return EXIT_USAGE;
        }
    }
    if (optind < argc) {
        fprintf(stderr, "error: unexpected argument '%s'\n", argv[optind]);
        return EXIT_USAGE;
    }
    return EXIT_OK;
}

int main(int argc, char **argv)
{
    struct config cfg;
    int rc = parse_args(argc, argv, &cfg);
    if (rc != EXIT_OK)
        return rc;

    const long expected = (long)cfg.threads * cfg.n; /* fits: MAX_THREADS * MAX_N < LONG_MAX */
    const char *vname = variant_names[cfg.variant];
    bool all_ok = true;

    for (int rep = 0; rep < cfg.reps; rep++) {
        struct result res;
        run_once(&cfg, &res);
        bool ok = (res.actual == expected);

        /* Output only after the timed region. */
        if (cfg.csv) {
            printf("counter,%s,%d,%ld,-,-,%d,%.9f,%.9f,%d\n", vname, cfg.threads, cfg.n, rep, res.wall_s,
                   res.cpu_s, ok ? 1 : 0);
        } else {
            printf("counter variant=%s threads=%d n=%ld rep=%d: expected=%ld actual=%ld lost=%ld "
                   "wall=%.6f s cpu=%.6f s -> %s\n",
                   vname, cfg.threads, cfg.n, rep, expected, res.actual, expected - res.actual, res.wall_s,
                   res.cpu_s,
                   cfg.variant == V_RACE ? "INFO (intended data race; a correct-looking value proves nothing)"
                   : ok                  ? "OK"
                                         : "FAIL");
        }
        /* Flush per rep (outside the timed region): a later fatal error ends the process with _exit,
         * which skips stdio buffers, so already finished reps must be written out now. */
        if (fflush(stdout) != 0)
            return EXIT_CHECK_FAILED;
        if (!ok && cfg.variant != V_RACE)
            all_ok = false; /* the race variant only reports lost updates */
    }
    return all_ok ? EXIT_OK : EXIT_CHECK_FAILED;
}
