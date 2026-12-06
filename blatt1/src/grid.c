/*
 * grid.c – Aufgabe 4-B and 5-B (--barrier cond | spin): Jacobi iteration on an
 *          N x N grid with T threads and two barriers per iteration.
 *
 * Problem: u[i][j] (N x N, including a constant border) is replaced K times by the average of its
 *   4 neighbours:  dst[i][j] = 0.25 * (src[i-1][j] + src[i+1][j] + src[i][j-1] + src[i][j+1])
 *   for the inner cells 1 <= i, j <= N-2. Two buffers u[0], u[1]: src = u[cur], dst = u[1-cur].
 *   Border (identical in both buffers, never written): top row 1.0, left column 0.5, others 0.0;
 *   inner cells start at 0.0.
 *
 * Partition: the inner rows 1..N-2 are split into T contiguous blocks
 *   lo(t) = 1 + t*(N-2)/T,  hi(t) = 1 + (t+1)*(N-2)/T   (rows lo..hi-1)
 *   With T > N-2 some blocks are empty; those threads compute nothing but STILL call both barriers
 *   (the barrier counts T participants, otherwise everybody else would wait forever).
 *
 * One iteration of thread t:
 *   compute rows lo..hi-1 of dst from src     (thread 0: F times with --imbalance F)
 *   barrier wait #1
 *   thread 0: cur = 1 - cur                   (the "swap"; only thread 0 writes cur)
 *   barrier wait #2
 *
 * Shared data:
 *   u[0], u[1] – the two grids. During the compute phase every thread writes only its own rows of dst
 *                and reads src (its own rows plus one halo row above and below, owned by neighbours).
 *                No thread writes src during the compute phase, so there is no conflict.
 *   cur        – index of the current src buffer. Written only by thread 0 between barrier #1 and #2,
 *                read by every thread at the start of each iteration (after barrier #2). No lock.
 * Invariant: at the start of iteration k (after barrier #2 of iteration k-1) u[cur] holds the
 *   complete result of k iterations, and nobody reads or writes the grids outside the compute phase.
 * Why it is correct (any interleaving):
 *   - Barrier #1: every write of iteration k into dst happens-before the swap and before any read in
 *     iteration k+1 (where dst becomes src). Without it a fast thread could read halo rows that its
 *     neighbour has not written yet.
 *   - Barrier #2: thread 0's write of cur happens-before every thread's read of cur in iteration k+1;
 *     and every thread's read of cur (and of src) in iteration k happened before barrier #1, so the
 *     write cannot race with them either. Without #2 a fast thread could read the old cur and compute
 *     into the buffer that slower threads still read as src (and it would be a data race on cur).
 *   - The happens-before edges come from the barrier: mutex unlock/lock pairs inside barrier_wait
 *     (barrier.h, "Memory ordering"); for the A5 spin barrier from its release/acquire atomics.
 *   - The arithmetic per cell is identical to the sequential reference (same expression, same operand
 *     order), so the expected difference is exactly 0; the stated criterion is max|diff| <= tol.
 *
 * Options that change the timing but not the result:
 *   --imbalance F  thread 0 computes its block F times (idempotent: same src -> same dst values).
 *                  Ignored by --barrier none (no thread blocks).
 *   --work W       W extra integer operations per computed row (private register, result discarded).
 * Neither can be removed by -O2: repeated block computations are separated by a compiler barrier
 * (empty asm with "memory" clobber: no instruction, no fence), and the W-loop keeps its accumulator
 * alive with an empty asm (same trick as `counter --variant local`). The stencil itself writes the
 * grid, which is read by the verification after the run, so it cannot be dropped either.
 *
 * Barrier selection: --barrier none|cond|spin. `none` runs the sequential reference algorithm in the
 * main thread (no threads, no barriers; T is reported as 1). cond = barrier.h (A4), spin =
 * spin_barrier.h (A5: same partition, same compute code, same two barriers per iteration; only the
 * barrier differs). Only grid_barrier_wait()/init/destroy know which barrier is used; this file has
 * no atomics itself.
 *
 * Timing: all arrays are allocated and initialized (pre-touched) before the start gate opens; the
 * threads are created and parked at the gate. Wall + CPU clocks are read right before the gate opens
 * and right after the last join. Verification (sequential reference, borders, range) is done after
 * the timed region.
 * CSV (PLAN §5): grid,<barrier>,T,N,K,imb=F;work=W,rep,wall_s,cpu_s,ok
 */
#include "barrier.h"
#include "common.h"
#include "spin_barrier.h"

#include <getopt.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Selectable barrier implementations. */
enum barrier_kind { BK_NONE, BK_COND, BK_SPIN };
static const char *const barrier_names[] = { "none", "cond", "spin" };

#define MAX_THREADS   1024L
#define MAX_SIZE      4096L /* 4 arrays of N*N doubles: 512 MiB at N = 4096 */
#define MAX_ITERS     1000000000L
#define MAX_IMBALANCE 1000L
#define MAX_WORK      10000000L

#define BORDER_TOP  1.0
#define BORDER_LEFT 0.5

struct config {
    enum barrier_kind kind;
    int threads;
    long size;
    long iters;
    long imbalance;
    long work;
    double tol;
    bool verify;
    int reps;
    bool csv;
};

struct grid_state {
    const struct config *cfg;
    double *u[2];
    int cur;                 /* written by thread 0 between barrier #1 and #2 only */
    struct barrier cond_bar;      /* BK_COND */
    struct spin_barrier spin_bar; /* BK_SPIN (A5) */
    struct start_gate gate;
};

struct worker_arg {
    struct grid_state *s;
    int tid;
};

/* ------------------------------------------------------------------------- grid helpers ---- */

static void grid_init(double *u, long N)
{
    for (long i = 0; i < N; i++)
        for (long j = 0; j < N; j++)
            u[i * N + j] = (i == 0) ? BORDER_TOP : (j == 0 ? BORDER_LEFT : 0.0);
}

/* W synthetic integer operations on a private register (simulated extra work per row). */
static void extra_work(long work)
{
    uint64_t acc = 0x9E3779B97F4A7C15u;
    for (long w = 0; w < work; w++) {
        acc = acc * 6364136223846793005u + 1442695040888963407u;
        __asm__ __volatile__("" : "+r"(acc)); /* optimisation barrier only: keeps the loop */
    }
}

/* Compute rows lo..hi-1 of dst from src (Jacobi, 4 neighbours). Reads rows lo-1..hi of src. */
static void compute_rows(const double *restrict src, double *restrict dst, long N, long lo, long hi, long work)
{
    for (long i = lo; i < hi; i++) {
        const double *up = src + (i - 1) * N, *mid = src + i * N, *down = src + (i + 1) * N;
        double *out = dst + i * N;
        for (long j = 1; j < N - 1; j++)
            out[j] = 0.25 * (up[j] + down[j] + mid[j - 1] + mid[j + 1]);
        extra_work(work);
    }
}

/* Sequential reference: K iterations on u[0]/u[1] starting with src = u[0]. Returns the final cur. */
static int run_sequential(double *u[2], long N, long iters, long work)
{
    int cur = 0;
    for (long k = 0; k < iters; k++) {
        compute_rows(u[cur], u[1 - cur], N, 1, N - 1, work);
        cur = 1 - cur;
    }
    return cur;
}

/* --------------------------------------------------------------------- barrier selection ---- */

static void grid_barrier_init(struct grid_state *s, int n)
{
    switch (s->cfg->kind) {
    case BK_NONE:
        break;
    case BK_COND:
        barrier_init(&s->cond_bar, n);
        break;
    case BK_SPIN:
        spin_barrier_init(&s->spin_bar, n);
        break;
    }
}

static void grid_barrier_wait(struct grid_state *s)
{
    switch (s->cfg->kind) {
    case BK_COND:
        (void)barrier_wait(&s->cond_bar);
        return;
    case BK_SPIN:
        (void)spin_barrier_wait(&s->spin_bar);
        return;
    case BK_NONE:
        break;
    }
    abort(); /* unreachable: no worker threads exist for BK_NONE */
}

static void grid_barrier_destroy(struct grid_state *s)
{
    switch (s->cfg->kind) {
    case BK_NONE:
        break;
    case BK_COND:
        barrier_destroy(&s->cond_bar);
        break;
    case BK_SPIN:
        spin_barrier_destroy(&s->spin_bar);
        break;
    }
}

/* ------------------------------------------------------------------------------ worker ---- */

static void *worker(void *arg)
{
    struct worker_arg *wa = arg;
    struct grid_state *s = wa->s;
    const struct config *cfg = s->cfg;
    const long N = cfg->size, T = cfg->threads, t = wa->tid;
    const long lo = 1 + t * (N - 2) / T;       /* may be == hi: empty block, still joins barriers */
    const long hi = 1 + (t + 1) * (N - 2) / T;
    const long times = (t == 0) ? cfg->imbalance : 1;

    gate_wait(&s->gate);

    for (long k = 0; k < cfg->iters; k++) {
        const int cur = s->cur; /* written by thread 0 before barrier #2 of the previous iteration */
        const double *src = s->u[cur];
        double *dst = s->u[1 - cur];
        for (long f = 0; f < times; f++) {
            compute_rows(src, dst, N, lo, hi, cfg->work);
            __asm__ __volatile__("" ::: "memory"); /* compiler barrier: each repetition really runs */
        }
        grid_barrier_wait(s); /* #1: all of dst is written */
        if (t == 0)
            s->cur = 1 - cur; /* the swap: between #1 and #2, by thread 0 only */
        grid_barrier_wait(s); /* #2: everybody sees the new cur; nobody still reads the old src */
    }
    return NULL;
}

/* ------------------------------------------------------------------------------ driver ---- */

struct result {
    double wall_s, cpu_s;
    double max_diff;  /* vs. sequential reference (NAN if not verified) */
    long bad_border;  /* border cells that changed (must be 0) */
    long bad_range;   /* inner cells outside [0, 1] or NaN (maximum principle; must be 0) */
    double checksum;  /* sum of all cells (information only) */
};

static void run_once(const struct config *cfg, struct result *res)
{
    const long N = cfg->size;
    const size_t cells = (size_t)N * (size_t)N;
    struct grid_state s = { .cfg = cfg, .cur = 0 };
    s.u[0] = xmalloc(cells * sizeof(double));
    s.u[1] = xmalloc(cells * sizeof(double));
    grid_init(s.u[0], N); /* also pre-touches every page before the timed region */
    grid_init(s.u[1], N);

    double w0, c0, w1, c1;
    if (cfg->kind == BK_NONE) {
        /* Sequential baseline: no threads, no barriers. */
        w0 = now_wall();
        c0 = now_cpu();
        s.cur = run_sequential(s.u, N, cfg->iters, cfg->work);
        w1 = now_wall();
        c1 = now_cpu();
    } else {
        const int T = cfg->threads;
        grid_barrier_init(&s, T);
        gate_init(&s.gate, T);
        pthread_t *tids = xmalloc((size_t)T * sizeof *tids);
        struct worker_arg *args = xmalloc((size_t)T * sizeof *args);
        for (int t = 0; t < T; t++) {
            args[t] = (struct worker_arg){ .s = &s, .tid = t };
            CHECK_PT(pthread_create(&tids[t], NULL, worker, &args[t]));
        }
        gate_await_ready(&s.gate);

        /* ---- timed region begins ---- */
        w0 = now_wall();
        c0 = now_cpu();
        gate_open(&s.gate);
        for (int t = 0; t < T; t++)
            CHECK_PT(pthread_join(tids[t], NULL));
        w1 = now_wall();
        c1 = now_cpu();
        /* ---- timed region ends ---- */

        free(args);
        free(tids);
        gate_destroy(&s.gate);
        grid_barrier_destroy(&s);
    }
    res->wall_s = w1 - w0;
    res->cpu_s = c1 - c0;

    /* ---- verification (after the timed region; all workers joined) ---- */
    const double *u = s.u[s.cur];
    res->bad_border = 0;
    res->bad_range = 0;
    res->checksum = 0.0;
    for (long i = 0; i < N; i++) {
        for (long j = 0; j < N; j++) {
            const double v = u[i * N + j];
            res->checksum += v;
            if (i == 0 || i == N - 1 || j == 0 || j == N - 1) {
                const double want = (i == 0) ? BORDER_TOP : (j == 0 ? BORDER_LEFT : 0.0);
                if (v != want || s.u[1 - s.cur][i * N + j] != want)
                    res->bad_border++;
            } else if (!(v >= 0.0 && v <= 1.0)) {
                res->bad_range++;
            }
        }
    }
    res->max_diff = NAN;
    if (cfg->verify) {
        double *ref[2] = { xmalloc(cells * sizeof(double)), xmalloc(cells * sizeof(double)) };
        grid_init(ref[0], N);
        grid_init(ref[1], N);
        const int rcur = run_sequential(ref, N, cfg->iters, 0);
        double md = 0.0;
        for (size_t c = 0; c < cells; c++) {
            const double d = fabs(u[c] - ref[rcur][c]);
            if (isnan(d) || d > md) /* a NaN sticks: no later d compares > NaN, so it is never replaced */
                md = d;
        }
        res->max_diff = md;
        free(ref[0]);
        free(ref[1]);
    }
    free(s.u[0]);
    free(s.u[1]);
}

static void usage(FILE *out, const char *prog)
{
    fprintf(out,
            "Usage: %s [options]\n"
            "Aufgabe 4-B: Jacobi 4-neighbour averaging on an N x N grid, T threads, row blocks,\n"
            "compute -> barrier -> thread 0 swaps -> barrier. Result is compared with a sequential reference.\n"
            "\n"
            "  --barrier B     none | cond | spin   (default: cond)\n"
            "                  none = sequential reference only (no threads, T reported as 1);\n"
            "                  spin = C11-atomics busy-waiting barrier (A5)\n"
            "  --threads T     number of threads, 1..%ld           (default: 4)\n"
            "  --size N        grid size incl. border, 3..%ld      (default: 256)\n"
            "  --iters K       iterations, 1..1e9                  (default: 100)\n"
            "  --imbalance F   thread 0 computes its block F times, 1..%ld (default: 1; ignored by none)\n"
            "  --work W        extra integer ops per computed row, 0..%ld (default: 0)\n"
            "  --tol X         max |parallel - reference| allowed (default: 1e-9)\n"
            "  --no-verify     skip the sequential reference (border/range checks still run)\n"
            "  --reps R        timed repetitions, prints R lines   (default: 1)\n"
            "  --csv           print only CSV lines: prog,variant,threads,param1,param2,param3,rep,wall_s,cpu_s,ok\n"
            "  --help          show this help\n"
            "\n"
            "Exit codes: 0 = all checks passed, 1 = check failed, 2 = usage error.\n",
            prog, MAX_THREADS, MAX_SIZE, MAX_IMBALANCE, MAX_WORK);
}

static int parse_args(int argc, char **argv, struct config *cfg)
{
    static const struct option opts[] = {
        { "barrier",   required_argument, NULL, 'b' },
        { "threads",   required_argument, NULL, 't' },
        { "size",      required_argument, NULL, 'N' },
        { "iters",     required_argument, NULL, 'K' },
        { "imbalance", required_argument, NULL, 'F' },
        { "work",      required_argument, NULL, 'W' },
        { "tol",       required_argument, NULL, 'x' },
        { "no-verify", no_argument,       NULL, 'n' },
        { "reps",      required_argument, NULL, 'r' },
        { "csv",       no_argument,       NULL, 'c' },
        { "help",      no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    long v;
    double d;
    int c;
    *cfg = (struct config){ .kind = BK_COND, .threads = 4, .size = 256, .iters = 100, .imbalance = 1, .work = 0,
                            .tol = 1e-9, .verify = true, .reps = 1, .csv = false };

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
                fprintf(stderr, "error: unknown barrier '%s' (available: none, cond, spin)\n", optarg);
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
        case 'N':
            if (!parse_long(optarg, 3, MAX_SIZE, &v)) {
                fprintf(stderr, "error: --size must be in 3..%ld\n", MAX_SIZE);
                return EXIT_USAGE;
            }
            cfg->size = v;
            break;
        case 'K':
            if (!parse_long(optarg, 1, MAX_ITERS, &v)) {
                fprintf(stderr, "error: --iters must be in 1..%ld\n", MAX_ITERS);
                return EXIT_USAGE;
            }
            cfg->iters = v;
            break;
        case 'F':
            if (!parse_long(optarg, 1, MAX_IMBALANCE, &v)) {
                fprintf(stderr, "error: --imbalance must be in 1..%ld\n", MAX_IMBALANCE);
                return EXIT_USAGE;
            }
            cfg->imbalance = v;
            break;
        case 'W':
            if (!parse_long(optarg, 0, MAX_WORK, &v)) {
                fprintf(stderr, "error: --work must be in 0..%ld\n", MAX_WORK);
                return EXIT_USAGE;
            }
            cfg->work = v;
            break;
        case 'x':
            if (!parse_double(optarg, 0.0, 1.0, &d)) {
                fprintf(stderr, "error: --tol must be a number in [0, 1]\n");
                return EXIT_USAGE;
            }
            cfg->tol = d;
            break;
        case 'n':
            cfg->verify = false;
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
    if (cfg->kind == BK_NONE)
        cfg->threads = 1; /* sequential baseline: no worker threads */
    return EXIT_OK;
}

int main(int argc, char **argv)
{
    struct config cfg;
    int rc = parse_args(argc, argv, &cfg);
    if (rc != EXIT_OK)
        return rc;

    const char *bname = barrier_names[cfg.kind];
    const long N = cfg.size;
    long idle = 0; /* threads with an empty row block (they still take part in both barriers) */
    if (cfg.kind != BK_NONE)
        for (long t = 0; t < cfg.threads; t++)
            if (1 + t * (N - 2) / cfg.threads == 1 + (t + 1) * (N - 2) / cfg.threads)
                idle++;
    bool all_ok = true;

    for (int rep = 0; rep < cfg.reps; rep++) {
        struct result res;
        run_once(&cfg, &res);
        bool ok = res.bad_border == 0 && res.bad_range == 0 && (!cfg.verify || res.max_diff <= cfg.tol);

        if (cfg.csv) {
            printf("grid,%s,%d,%ld,%ld,imb=%ld;work=%ld,%d,%.9f,%.9f,%d\n", bname, cfg.threads, N, cfg.iters,
                   cfg.imbalance, cfg.work, rep, res.wall_s, res.cpu_s, ok ? 1 : 0);
        } else {
            char diff[64];
            if (cfg.verify)
                snprintf(diff, sizeof diff, "%.3g", res.max_diff);
            else
                snprintf(diff, sizeof diff, "not-verified");
            printf("grid barrier=%s threads=%d size=%ld iters=%ld imb=%ld work=%ld rep=%d: idle_threads=%ld "
                   "max_abs_diff=%s tol=%.3g bad_border=%ld bad_range=%ld checksum=%.12g wall=%.6f s cpu=%.6f s "
                   "-> %s\n",
                   bname, cfg.threads, N, cfg.iters, cfg.imbalance, cfg.work, rep, idle, diff, cfg.tol,
                   res.bad_border, res.bad_range, res.checksum, res.wall_s, res.cpu_s, ok ? "OK" : "FAIL");
        }
        if (fflush(stdout) != 0)
            return EXIT_CHECK_FAILED;
        if (!ok)
            all_ok = false;
    }
    return all_ok ? EXIT_OK : EXIT_CHECK_FAILED;
}
