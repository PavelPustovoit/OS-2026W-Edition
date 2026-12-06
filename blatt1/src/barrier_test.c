/*
 * barrier_test.c – Aufgabe 4-A and 5-B test driver: --barrier cond (barrier.h) or spin (spin_barrier.h).
 *
 * T threads run R rounds through the barrier selected with --barrier. Per round (verify mode):
 *     [jitter] lock(test_m); arrived++; unlock     -- announce: "I am in round r"
 *     barrier wait #1
 *     lock(test_m); check arrived == (r+1)*T; unlock
 *     [jitter] barrier wait #2
 * Why the check is exact: before wait #1 of round r every thread has incremented `arrived` for rounds
 * 0..r (nobody leaves #1 early => arrived >= (r+1)*T). No thread can increment for round r+1 before it
 * has left wait #2 of round r, which needs all T threads to have arrived at #2, i.e. to have finished
 * their check (=> arrived <= (r+1)*T). So a barrier that lets a thread through too early, or mixes up
 * two rounds, makes some check fail (or deadlocks: the test scripts run everything under `timeout`).
 * In addition every barrier wait must return BARRIER_SERIAL_THREAD to exactly one thread:
 * sum of serial returns == number of barrier rounds.
 *
 * --no-verify: one barrier wait per round and nothing else (pure barrier cost for E4a: wall/rounds =
 *   time per barrier); only the serial-return count is checked.
 * --jitter-us J: random work 0..J µs (nanosleep) before each wait -> uneven speeds. WORK SIMULATION
 *   ONLY; correctness does not depend on it.
 * --spurious-us U (cond barrier only, test option, not for timing; U >= 1): an extra "injector" thread
 *   broadcasts the barrier's condition variable every ~U µs while the workers run. Between two
 *   injections it blocks in pthread_cond_timedwait (U = 0 is rejected: an already expired deadline
 *   would turn the injector into a polling loop, i.e. busy waiting outside A5). For the barrier this
 *   is indistinguishable from spurious wake-ups, so it tests that barrier_wait re-checks its predicate
 *   in a `while` loop (with `if`, a woken thread would leave too early and a check fails). The injector
 *   reaches into the barrier's fields on purpose (it locks b.m like a waiter would); POSIX allows
 *   signalling a condition variable at any time.
 *
 * Shared data:
 *   arrived, errors, done          – protected by test_m
 *   the barrier                    – its own synchronization (barrier.h)
 *   serial[tid], injections        – written by one thread only, read by main after pthread_join
 *   gate                           – start gate (common.h)
 * Barrier selection: enum barrier_kind + test_barrier_wait() (BK_COND: barrier.h, BK_SPIN:
 * spin_barrier.h); nothing else in this file depends on the barrier type. This file itself has no
 * atomics: all busy waiting happens inside spin_barrier_wait (A5).
 *
 * CSV (PLAN §5): barrier_test,<barrier>,T,R,J,verify=0|1;spur=U|off,rep,wall_s,cpu_s,ok
 * Timed region: gate open -> join of all workers (the injector's stop/join is outside).
 */
#include "barrier.h"
#include "common.h"
#include "spin_barrier.h"

#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Selectable barrier implementations. */
enum barrier_kind { BK_COND, BK_SPIN };
static const char *const barrier_names[] = { "cond", "spin" };

#define MAX_THREADS 1024L
#define MAX_ROUNDS  1000000000L
#define MAX_JITTER  1000000L /* µs */

struct config {
    enum barrier_kind kind;
    int threads;
    long rounds;
    long jitter_us;
    long spurious_us; /* < 0: no injector */
    bool verify;
    uint64_t seed;
    int reps;
    bool csv;
};

struct test_state {
    const struct config *cfg;
    struct barrier cond_bar;      /* BK_COND */
    struct spin_barrier spin_bar; /* BK_SPIN (A5) */
    struct start_gate gate;

    pthread_mutex_t test_m; /* protects arrived, errors, done */
    pthread_cond_t done_cv; /* injector waits here (period / stop) */
    long arrived;
    long errors;
    bool done;

    uint64_t rep_seed;
    long *serial;    /* serial[tid]: number of BARRIER_SERIAL_THREAD returns; one writer each */
    long injections; /* written by the injector only, read after its join */
};

struct worker_arg {
    struct test_state *s;
    int tid;
};

/* The one place that knows which barrier is used. */
static int test_barrier_wait(struct test_state *s)
{
    switch (s->cfg->kind) {
    case BK_COND:
        return barrier_wait(&s->cond_bar);
    case BK_SPIN:
        return spin_barrier_wait(&s->spin_bar) == SPIN_BARRIER_SERIAL_THREAD ? BARRIER_SERIAL_THREAD : 0;
    }
    abort(); /* unreachable: kind is validated by parse_args */
}

static void jitter(uint64_t *rng, long jitter_us)
{
    if (jitter_us > 0)
        simulate_work_ns((long)rng_below(rng, (uint64_t)jitter_us * 1000 + 1)); /* simulation only */
}

static void *worker(void *arg)
{
    struct worker_arg *wa = arg;
    struct test_state *s = wa->s;
    const struct config *cfg = s->cfg;
    const long n = cfg->threads;
    uint64_t rng = rng_seed_for_thread(s->rep_seed, wa->tid);
    long serial = 0; /* private */

    gate_wait(&s->gate);

    for (long r = 0; r < cfg->rounds; r++) {
        jitter(&rng, cfg->jitter_us);
        if (cfg->verify) {
            CHECK_PT(pthread_mutex_lock(&s->test_m));
            s->arrived++;
            CHECK_PT(pthread_mutex_unlock(&s->test_m));
        }
        if (test_barrier_wait(s) == BARRIER_SERIAL_THREAD)
            serial++;
        if (cfg->verify) {
            CHECK_PT(pthread_mutex_lock(&s->test_m));
            if (s->arrived != (r + 1) * n)
                s->errors++; /* somebody left too early or entered the next round too soon */
            CHECK_PT(pthread_mutex_unlock(&s->test_m));
            jitter(&rng, cfg->jitter_us);
            if (test_barrier_wait(s) == BARRIER_SERIAL_THREAD)
                serial++;
        }
    }
    s->serial[wa->tid] = serial; /* own slot; main reads it after pthread_join */
    return NULL;
}

/* Absolute CLOCK_REALTIME deadline us microseconds from now (default clock of pthread_cond_timedwait). */
static struct timespec deadline_after_us(long us)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0)
        die_errno("clock_gettime(CLOCK_REALTIME)", __FILE__, __LINE__);
    ts.tv_sec += us / 1000000L;
    ts.tv_nsec += (us % 1000000L) * 1000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    return ts;
}

/* Spurious wake-up injector (cond barrier only). The timed wait only sets the injection period;
 * the loop ends when main sets done (under test_m) and broadcasts done_cv. Not busy waiting: between
 * two injections the thread blocks in pthread_cond_timedwait. */
static void *injector(void *arg)
{
    struct test_state *s = arg;
    long count = 0;
    CHECK_PT(pthread_mutex_lock(&s->test_m));
    while (!s->done) {
        CHECK_PT(pthread_mutex_unlock(&s->test_m));

        /* For the barrier this is a spurious wake-up of every current waiter. */
        CHECK_PT(pthread_mutex_lock(&s->cond_bar.m));
        CHECK_PT(pthread_cond_broadcast(&s->cond_bar.cv));
        CHECK_PT(pthread_mutex_unlock(&s->cond_bar.m));
        count++;

        CHECK_PT(pthread_mutex_lock(&s->test_m));
        if (!s->done) {
            struct timespec dl = deadline_after_us(s->cfg->spurious_us);
            int rc = pthread_cond_timedwait(&s->done_cv, &s->test_m, &dl);
            if (rc != 0 && rc != ETIMEDOUT)
                die_pt("pthread_cond_timedwait(&s->done_cv, &s->test_m, &dl)", rc, __FILE__, __LINE__);
        }
    }
    CHECK_PT(pthread_mutex_unlock(&s->test_m));
    s->injections = count; /* read by main after pthread_join */
    return NULL;
}

struct result {
    long waits_per_thread;
    long serial_total;
    long errors;
    long injections;
    double wall_s;
    double cpu_s;
};

static void run_once(const struct config *cfg, int rep, struct result *res)
{
    const int T = cfg->threads;
    struct test_state s = { .cfg = cfg, .arrived = 0, .errors = 0, .done = false, .injections = 0 };
    s.rep_seed = cfg->seed ^ (UINT64_C(0xD1B54A32D192ED03) * (uint64_t)(rep + 1));
    s.serial = xcalloc((size_t)T, sizeof *s.serial);
    switch (cfg->kind) {
    case BK_COND:
        barrier_init(&s.cond_bar, T);
        break;
    case BK_SPIN:
        spin_barrier_init(&s.spin_bar, T);
        break;
    }
    CHECK_PT(pthread_mutex_init(&s.test_m, NULL));
    CHECK_PT(pthread_cond_init(&s.done_cv, NULL));
    gate_init(&s.gate, T);

    pthread_t *tids = xmalloc((size_t)T * sizeof *tids);
    struct worker_arg *args = xmalloc((size_t)T * sizeof *args);
    for (int t = 0; t < T; t++) {
        args[t] = (struct worker_arg){ .s = &s, .tid = t };
        CHECK_PT(pthread_create(&tids[t], NULL, worker, &args[t]));
    }
    pthread_t inj;
    const bool use_injector = cfg->spurious_us >= 0;
    if (use_injector)
        CHECK_PT(pthread_create(&inj, NULL, injector, &s));

    gate_await_ready(&s.gate);

    /* ---- timed region begins ---- */
    double w0 = now_wall();
    double c0 = now_cpu();
    gate_open(&s.gate);
    for (int t = 0; t < T; t++)
        CHECK_PT(pthread_join(tids[t], NULL));
    double w1 = now_wall();
    double c1 = now_cpu();
    /* ---- timed region ends ---- */

    if (use_injector) {
        CHECK_PT(pthread_mutex_lock(&s.test_m));
        s.done = true;
        CHECK_PT(pthread_cond_broadcast(&s.done_cv));
        CHECK_PT(pthread_mutex_unlock(&s.test_m));
        CHECK_PT(pthread_join(inj, NULL));
    }

    /* All threads are joined: their writes happen-before these reads. */
    res->waits_per_thread = cfg->rounds * (cfg->verify ? 2 : 1);
    res->serial_total = 0;
    for (int t = 0; t < T; t++)
        res->serial_total += s.serial[t];
    res->errors = s.errors;
    if (cfg->verify && s.arrived != cfg->rounds * T)
        res->errors++;
    res->injections = s.injections;
    res->wall_s = w1 - w0;
    res->cpu_s = c1 - c0;

    free(args);
    free(tids);
    free(s.serial);
    gate_destroy(&s.gate);
    CHECK_PT(pthread_cond_destroy(&s.done_cv));
    CHECK_PT(pthread_mutex_destroy(&s.test_m));
    switch (cfg->kind) {
    case BK_COND:
        barrier_destroy(&s.cond_bar);
        break;
    case BK_SPIN:
        spin_barrier_destroy(&s.spin_bar);
        break;
    }
}

static void usage(FILE *out, const char *prog)
{
    fprintf(out,
            "Usage: %s [options]\n"
            "Aufgabe 4-A / 5-B: T threads pass a reusable barrier R times; checks that nobody leaves a round early\n"
            "and that exactly one thread per round gets BARRIER_SERIAL_THREAD.\n"
            "\n"
            "  --barrier B      cond (mutex + condition variable) | spin (C11 atomics, busy waiting, A5)\n"
            "                                                            (default: cond)\n"
            "  --threads T      number of threads, 1..%ld                (default: 4)\n"
            "  --rounds R       rounds, 1..1e9                            (default: 100000)\n"
            "  --jitter-us J    random work 0..J us before each wait (simulation only, default: 0)\n"
            "  --no-verify      one barrier per round, no checks except the serial count (timing, E4a)\n"
            "  --spurious-us U  test only: extra thread broadcasts the barrier's condition variable every\n"
            "                   ~U us, U in 1..1e6 (simulated spurious wake-ups; cond only; not for timing)\n"
            "  --seed S         base seed of the jitter PRNG               (default: 1)\n"
            "  --reps R         timed repetitions, prints R lines          (default: 1)\n"
            "  --csv            print only CSV lines: prog,variant,threads,param1,param2,param3,rep,wall_s,cpu_s,ok\n"
            "  --help           show this help\n"
            "\n"
            "Exit codes: 0 = all checks passed, 1 = check failed, 2 = usage error.\n",
            prog, MAX_THREADS);
}

static int parse_args(int argc, char **argv, struct config *cfg)
{
    static const struct option opts[] = {
        { "barrier",     required_argument, NULL, 'b' },
        { "threads",     required_argument, NULL, 't' },
        { "rounds",      required_argument, NULL, 'R' },
        { "jitter-us",   required_argument, NULL, 'j' },
        { "no-verify",   no_argument,       NULL, 'n' },
        { "spurious-us", required_argument, NULL, 'u' },
        { "seed",        required_argument, NULL, 's' },
        { "reps",        required_argument, NULL, 'r' },
        { "csv",         no_argument,       NULL, 'c' },
        { "help",        no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    long v;
    int c;
    *cfg = (struct config){ .kind = BK_COND, .threads = 4, .rounds = 100000, .jitter_us = 0, .spurious_us = -1,
                            .verify = true, .seed = 1, .reps = 1, .csv = false };

    opterr = 0;
    while ((c = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        switch (c) {
        case 'b': {
            bool found = false;
            for (int i = 0; i < (int)(sizeof barrier_names / sizeof barrier_names[0]); i++) {
                if (strcmp(optarg, barrier_names[i]) == 0) {
                    cfg->kind = (enum barrier_kind)i;
                    found = true;
                }
            }
            if (!found) {
                fprintf(stderr, "error: unknown barrier '%s' (available: cond, spin)\n", optarg);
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
        case 'R':
            if (!parse_long(optarg, 1, MAX_ROUNDS, &v)) {
                fprintf(stderr, "error: --rounds must be in 1..%ld\n", MAX_ROUNDS);
                return EXIT_USAGE;
            }
            cfg->rounds = v;
            break;
        case 'j':
            if (!parse_long(optarg, 0, MAX_JITTER, &v)) {
                fprintf(stderr, "error: --jitter-us must be in 0..%ld\n", MAX_JITTER);
                return EXIT_USAGE;
            }
            cfg->jitter_us = v;
            break;
        case 'n':
            cfg->verify = false;
            break;
        case 'u':
            /* >= 1: with 0 the injector's deadline is always expired and it would poll (busy waiting). */
            if (!parse_long(optarg, 1, MAX_JITTER, &v)) {
                fprintf(stderr, "error: --spurious-us must be in 1..%ld\n", MAX_JITTER);
                return EXIT_USAGE;
            }
            cfg->spurious_us = v;
            break;
        case 's':
            if (!parse_long(optarg, 0, 0x7fffffffffffffffL, &v)) {
                fprintf(stderr, "error: --seed must be a non-negative integer\n");
                return EXIT_USAGE;
            }
            cfg->seed = (uint64_t)v;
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
    if (cfg->spurious_us >= 0 && cfg->kind != BK_COND) {
        fprintf(stderr, "error: --spurious-us needs --barrier cond (only it has a condition variable)\n");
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

    const char *bname = barrier_names[cfg.kind];
    char spur[32];
    if (cfg.spurious_us >= 0)
        snprintf(spur, sizeof spur, "%ld", cfg.spurious_us);
    else
        snprintf(spur, sizeof spur, "off");
    bool all_ok = true;

    for (int rep = 0; rep < cfg.reps; rep++) {
        struct result res;
        run_once(&cfg, rep, &res);
        const long expected_serial = res.waits_per_thread; /* one serial thread per barrier round */
        bool ok = res.errors == 0 && res.serial_total == expected_serial;

        if (cfg.csv) {
            printf("barrier_test,%s,%d,%ld,%ld,verify=%d;spur=%s,%d,%.9f,%.9f,%d\n", bname, cfg.threads, cfg.rounds,
                   cfg.jitter_us, cfg.verify ? 1 : 0, spur, rep, res.wall_s, res.cpu_s, ok ? 1 : 0);
        } else {
            printf("barrier_test barrier=%s threads=%d rounds=%ld jitter_us=%ld verify=%d spurious_us=%s rep=%d: "
                   "barrier_rounds=%ld serial=%ld errors=%ld injections=%ld wall=%.6f s cpu=%.6f s "
                   "(%.1f ns per barrier) -> %s\n",
                   bname, cfg.threads, cfg.rounds, cfg.jitter_us, cfg.verify ? 1 : 0, spur, rep, expected_serial,
                   res.serial_total, res.errors, res.injections, res.wall_s, res.cpu_s,
                   res.wall_s * 1e9 / (double)expected_serial, ok ? "OK" : "FAIL");
        }
        if (fflush(stdout) != 0)
            return EXIT_CHECK_FAILED;
        if (!ok)
            all_ok = false;
    }
    return all_ok ? EXIT_OK : EXIT_CHECK_FAILED;
}
