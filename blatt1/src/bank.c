/*
 * bank.c – Aufgabe 3 driver: T threads each propose X random transfers between A accounts
 * (one mutex per account, see accounts.h for the correctness and deadlock-freedom argument).
 *
 * Protocol of one repetition:
 *   main: init A accounts with balance B; create T workers (+ 1 auditor with --audit); all park at a
 *         start gate.
 *         read clocks, open the gate                                   ---- timed region begins
 *         wait until all T workers reported "finished" (done monitor below; with a watchdog timeout
 *         if --deadlock-timeout S > 0), join workers and auditor, read clocks ---- timed region ends
 *         verify (below), print one line.
 *   worker t: own PRNG, seed = rng_seed_for_thread(seed, t) (common.c: seed ^ golden * (t+1)).
 *         For i in 0..X-1: draw (from, to != from, amount in [1, M]), call bank_transfer, count
 *         ok / rejected. The draws NEVER depend on the outcome: every thread makes exactly X proposals,
 *         and the proposal list of thread t depends only on (seed, t, A, M), not on T, B, the lock order
 *         or the interleaving (shown with --dump-proposals). The seed is the same in every rep, so all
 *         reps run identical proposals and only the interleaving differs.
 *   auditor (--audit): takes consistent snapshots (bank_snapshot: all locks in index order) every U µs
 *         while the workers run, plus one at the end, and checks sum == A*B, min >= 0 and lowest >= 0 in each.
 *
 * Done monitor (done_m, done_cv, finished): each worker increments `finished` under done_m and
 * broadcasts done_cv when it ends. main and the auditor wait for `finished == T` in a while loop.
 *   - main uses pthread_cond_wait, or pthread_cond_timedwait with the watchdog deadline.
 *   - the auditor uses pthread_cond_timedwait with a deadline U µs ahead: the timeout only sets the
 *     snapshot PERIOD; a snapshot is correct at any time, so correctness never depends on it.
 *
 * Watchdog (--deadlock-timeout S): DETECTION ONLY, NOT SYNCHRONIZATION. If the workers have not all
 * finished S seconds after the start, main reports "DEADLOCK suspected", lists which of the first
 * accounts are locked (pthread_mutex_trylock -> EBUSY), and ends the process with _exit(1): blocked
 * threads can never be joined, and their mutexes cannot be destroyed. This is the only path that does
 * not free its resources. Default: 0 (off) for ordered, 5 s for naive.
 *
 * Shared data:
 *   bank          – balances, each protected by its own mutex (accounts.h).
 *   finished      – protected by done_m.
 *   gate          – start gate, own mutex (common.h).
 *   config values – read-only while threads run.
 *   struct worker / struct auditor – written only by their own thread, read by main after
 *                   pthread_join (join gives happens-before). Hot counters live in locals and are
 *                   stored once at the end (no false sharing between neighbouring structs).
 *
 * Verification (after the timed region, all threads joined):
 *   - sum of balances == A*B (I1), every balance >= 0 (I2), and no balance was EVER negative during
 *     the run (per-account low-water mark `lowest`, kept under the account lock, see accounts.h);
 *   - ok + rejected == T*X (every proposal was made and counted exactly once);
 *   - --audit: at least one snapshot, and every snapshot had sum == A*B and min >= 0;
 *   - T == 1: the run is deterministic, so the final balances and the ok count must equal a
 *     sequential replay of the same proposals without threads and locks (reference result);
 *   - bank_destroy: every mutex must be unlocked (pthread_mutex_destroy would fail with EBUSY).
 */
#include "accounts.h"
#include "common.h"

#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_THREADS   1024L
#define MAX_ACCOUNTS  1000000L
#define MAX_INITIAL   1000000000000L /* A * B <= 1e18 < LONG_MAX: the sum cannot overflow */
#define MAX_AMOUNT    1000000000000L
#define MAX_TRANSFERS 1000000000L
#define MAX_DUMP      10000000L      /* X limit for --dump-proposals (memory of the record) */
#define MAX_AUDIT_US  1000000L

struct config {
    int accounts;   /* A */
    long initial;   /* B */
    long transfers; /* X, proposals per thread */
    long max_amount;/* M */
    int threads;    /* T */
    enum lock_order order;
    bool audit;
    long audit_us;  /* snapshot period of the auditor */
    double deadlock_timeout; /* watchdog in seconds, 0 = off */
    int dump_tid;   /* thread whose proposals are printed, -1 = none */
    uint64_t seed;
    int reps;
    bool csv;
};

struct proposal {
    int from, to;
    long amount;
};

/* The ONLY source of proposals (workers, dump and sequential replay all use it). It draws a fixed
 * number of random values per call and never looks at balances or outcomes. */
static struct proposal draw_proposal(uint64_t *rng, int accounts, long max_amount)
{
    struct proposal p;
    p.from = (int)rng_below(rng, (uint64_t)accounts);
    /* to != from without a redraw loop: skip from by an offset in [1, A-1]. */
    p.to = (int)((p.from + 1 + (int)rng_below(rng, (uint64_t)accounts - 1)) % accounts);
    p.amount = 1 + (long)rng_below(rng, (uint64_t)max_amount);
    return p;
}

/* Shared by all threads of one repetition. */
struct shared {
    struct bank bank;
    struct start_gate gate;
    const struct config *cfg; /* read-only */
    pthread_mutex_t done_m;   /* protects finished */
    pthread_cond_t done_cv;   /* broadcast when a worker finishes */
    int finished;             /* number of workers that made all X proposals */
};

struct worker {
    pthread_t tid;
    struct shared *s;
    int id;
    struct proposal *record; /* non-NULL only for the --dump-proposals thread (private) */
    long ok, rejected;       /* written once at the end, read by main after join */
};

struct auditor {
    pthread_t tid;
    struct shared *s;
    long snapshots;     /* written by the auditor only, read by main after join */
    long bad_snapshots; /* snapshots with sum != A*B or min < 0 (must be 0) */
};

/* Absolute CLOCK_REALTIME deadline `sec` seconds from now (pthread_cond_timedwait uses CLOCK_REALTIME
 * by default). A clock jump can only change the period / watchdog delay, never correctness. */
static struct timespec deadline_after(double sec)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0)
        die_errno("clock_gettime(CLOCK_REALTIME)", __FILE__, __LINE__);
    long whole = (long)sec;
    long ns = (long)((sec - (double)whole) * 1e9);
    ts.tv_sec += whole;
    ts.tv_nsec += ns;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    return ts;
}

/* pthread_cond_timedwait with the error check of CHECK_PT. Returns false on timeout. */
static bool cond_timedwait(pthread_cond_t *cv, pthread_mutex_t *m, const struct timespec *deadline)
{
    int rc = pthread_cond_timedwait(cv, m, deadline);
    if (rc == ETIMEDOUT)
        return false;
    if (rc != 0)
        die_pt("pthread_cond_timedwait(cv, m, deadline)", rc, __FILE__, __LINE__);
    return true;
}

static void *worker_main(void *arg)
{
    struct worker *w = arg;
    struct shared *s = w->s;
    const struct config *cfg = s->cfg;
    const long x = cfg->transfers;
    uint64_t rng = rng_seed_for_thread(cfg->seed, w->id); /* private PRNG, seeded from the thread id */
    long ok = 0, rejected = 0;

    gate_wait(&s->gate);
    for (long i = 0; i < x; i++) {
        struct proposal p = draw_proposal(&rng, cfg->accounts, cfg->max_amount);
        if (w->record != NULL)
            w->record[i] = p; /* private array, printed by main after join */
        if (bank_transfer(&s->bank, p.from, p.to, p.amount, cfg->order))
            ok++;
        else
            rejected++;
    }
    w->ok = ok;
    w->rejected = rejected;

    CHECK_PT(pthread_mutex_lock(&s->done_m));
    s->finished++;
    CHECK_PT(pthread_cond_broadcast(&s->done_cv)); /* main AND the auditor wait on done_cv */
    CHECK_PT(pthread_mutex_unlock(&s->done_m));
    return NULL;
}

static void audit_once(struct auditor *a)
{
    const struct config *cfg = a->s->cfg;
    long sum, min_balance, lowest_ever;
    bank_snapshot(&a->s->bank, &sum, &min_balance, &lowest_ever);
    a->snapshots++;
    if (sum != (long)cfg->accounts * cfg->initial || min_balance < 0 || lowest_ever < 0)
        a->bad_snapshots++;
}

static void *auditor_main(void *arg)
{
    struct auditor *a = arg;
    struct shared *s = a->s;
    const double period = (double)s->cfg->audit_us * 1e-6;
    bool done = false;

    gate_wait(&s->gate);
    while (!done) {
        audit_once(a); /* consistent snapshot while transfers run */

        /* Wait until the period has passed OR all workers finished, whichever comes first. */
        struct timespec dl = deadline_after(period);
        CHECK_PT(pthread_mutex_lock(&s->done_m));
        while (s->finished < s->cfg->threads)
            if (!cond_timedwait(&s->done_cv, &s->done_m, &dl))
                break; /* period over: next snapshot */
        done = s->finished == s->cfg->threads;
        CHECK_PT(pthread_mutex_unlock(&s->done_m));
    }
    audit_once(a); /* final snapshot: after the last transfer of every worker */
    return NULL;
}

/* Watchdog fired: report and end the process. DETECTION ONLY. Threads blocked in pthread_mutex_lock
 * cannot be joined, so we cannot clean up; _exit is the documented exception to "free everything". */
_Noreturn static void report_deadlock(const struct config *cfg, struct shared *s, int finished)
{
    fflush(stdout); /* lines of earlier reps */
    fprintf(stderr,
            "DEADLOCK suspected after %.3f s: %d of %d workers did not finish (lock order: %s).\n"
            "This is detection only; the blocked threads cannot be joined, exiting with _exit(1).\n",
            cfg->deadlock_timeout, cfg->threads - finished, cfg->threads,
            cfg->order == LOCK_NAIVE ? "naive" : "ordered");
    int show = cfg->accounts < 16 ? cfg->accounts : 16;
    for (int i = 0; i < show; i++) {
        int rc = pthread_mutex_trylock(&s->bank.acc[i].m);
        if (rc == 0) {
            CHECK_PT(pthread_mutex_unlock(&s->bank.acc[i].m));
            fprintf(stderr, "  account %d: free\n", i);
        } else if (rc == EBUSY) {
            fprintf(stderr, "  account %d: LOCKED (held by a blocked worker)\n", i);
        } else {
            die_pt("pthread_mutex_trylock", rc, __FILE__, __LINE__);
        }
    }
    fprintf(stderr, "(If no account is LOCKED, the run may just be slow: increase --deadlock-timeout.)\n");
    _exit(EXIT_CHECK_FAILED);
}

struct result {
    double wall_s, cpu_s;
    long sum, expected_sum, min_balance, lowest_ever;
    long ok, rejected;
    long snapshots, bad_snapshots;
    bool replay_checked, replay_ok;
    bool pass;
};

/* T == 1: apply the proposals of thread 0 sequentially (no threads, no locks) -> reference result. */
static bool replay_matches(const struct config *cfg, const struct bank *b, long ok_threaded)
{
    long *bal = xmalloc((size_t)cfg->accounts * sizeof *bal);
    for (int i = 0; i < cfg->accounts; i++)
        bal[i] = cfg->initial;
    uint64_t rng = rng_seed_for_thread(cfg->seed, 0);
    long ok = 0;
    for (long i = 0; i < cfg->transfers; i++) {
        struct proposal p = draw_proposal(&rng, cfg->accounts, cfg->max_amount);
        if (bal[p.from] >= p.amount) {
            bal[p.from] -= p.amount;
            bal[p.to] += p.amount;
            ok++;
        }
    }
    bool same = ok == ok_threaded;
    for (int i = 0; i < cfg->accounts && same; i++)
        same = bal[i] == b->acc[i].balance; /* all threads joined: plain reads are safe */
    free(bal);
    return same;
}

static void run_once(const struct config *cfg, int rep, struct result *res)
{
    const int T = cfg->threads;
    struct shared s = { .cfg = cfg, .finished = 0 };
    bank_init(&s.bank, cfg->accounts, cfg->initial);
    gate_init(&s.gate, T + (cfg->audit ? 1 : 0));
    CHECK_PT(pthread_mutex_init(&s.done_m, NULL));
    CHECK_PT(pthread_cond_init(&s.done_cv, NULL));

    struct worker *w = xcalloc((size_t)T, sizeof *w);
    struct auditor aud = { .s = &s };
    struct proposal *record = NULL;
    if (cfg->dump_tid >= 0 && rep == 0) {
        record = xmalloc((size_t)cfg->transfers * sizeof *record);
        memset(record, 0, (size_t)cfg->transfers * sizeof *record); /* pre-fault before the timed region */
    }

    for (int t = 0; t < T; t++) {
        w[t].s = &s;
        w[t].id = t;
        w[t].record = (t == cfg->dump_tid) ? record : NULL;
        CHECK_PT(pthread_create(&w[t].tid, NULL, worker_main, &w[t]));
    }
    if (cfg->audit)
        CHECK_PT(pthread_create(&aud.tid, NULL, auditor_main, &aud));

    gate_await_ready(&s.gate); /* all threads exist and are parked */

    /* ---- timed region begins ---- */
    double w0 = now_wall();
    double c0 = now_cpu();
    struct timespec watchdog = deadline_after(cfg->deadlock_timeout);
    gate_open(&s.gate);

    CHECK_PT(pthread_mutex_lock(&s.done_m));
    while (s.finished < T) {
        if (cfg->deadlock_timeout <= 0)
            CHECK_PT(pthread_cond_wait(&s.done_cv, &s.done_m));
        else if (!cond_timedwait(&s.done_cv, &s.done_m, &watchdog))
            break; /* watchdog expired: checked below */
    }
    int finished = s.finished;
    CHECK_PT(pthread_mutex_unlock(&s.done_m));
    if (finished < T)
        report_deadlock(cfg, &s, finished); /* does not return */

    for (int t = 0; t < T; t++)
        CHECK_PT(pthread_join(w[t].tid, NULL));
    if (cfg->audit)
        CHECK_PT(pthread_join(aud.tid, NULL));
    double w1 = now_wall();
    double c1 = now_cpu();
    /* ---- timed region ends ---- */

    *res = (struct result){ .wall_s = w1 - w0, .cpu_s = c1 - c0 };

    /* Verification: all threads are joined, their writes happen-before these reads. */
    for (int t = 0; t < T; t++) {
        res->ok += w[t].ok;
        res->rejected += w[t].rejected;
    }
    bank_snapshot(&s.bank, &res->sum, &res->min_balance, &res->lowest_ever);
    res->expected_sum = (long)cfg->accounts * cfg->initial;
    res->snapshots = aud.snapshots;
    res->bad_snapshots = aud.bad_snapshots;
    res->replay_checked = (T == 1);
    res->replay_ok = res->replay_checked ? replay_matches(cfg, &s.bank, res->ok) : true;

    res->pass = res->sum == res->expected_sum && res->min_balance >= 0 && res->lowest_ever >= 0 &&
                res->ok + res->rejected == (long)T * cfg->transfers && res->replay_ok &&
                (!cfg->audit || (res->snapshots >= 1 && res->bad_snapshots == 0));

    if (record != NULL) { /* reproducibility demo (never in --csv mode) */
        for (long i = 0; i < cfg->transfers; i++)
            printf("proposal tid=%d i=%ld from=%d to=%d amount=%ld\n", cfg->dump_tid, i, record[i].from,
                   record[i].to, record[i].amount);
        free(record);
    }

    free(w);
    CHECK_PT(pthread_cond_destroy(&s.done_cv));
    CHECK_PT(pthread_mutex_destroy(&s.done_m));
    gate_destroy(&s.gate);
    bank_destroy(&s.bank); /* fails (EBUSY -> exit 1) if any account is still locked */
}

/* ---------------------------------------------------------------------------------- CLI ---- */

static void usage(FILE *out, const char *prog)
{
    fprintf(out,
            "Usage: %s [options]\n"
            "Aufgabe 3: T threads each propose X random transfers between A accounts (one mutex per\n"
            "account). Checks: sum of balances preserved, no negative balance, ok + rejected == T*X.\n"
            "\n"
            "  --accounts A          number of accounts, 2..%ld                  (default: 16)\n"
            "  --initial B           initial balance per account, 0..%ld   (default: 1000)\n"
            "  --threads T           worker threads, 1..%ld                         (default: 4)\n"
            "  --transfers X         proposals per thread, 1..%ld            (default: 100000)\n"
            "  --max-amount M        amount drawn uniformly from 1..M             (default: 500)\n"
            "  --lock-order O        ordered (lower index first, deadlock-free) | naive (from, then to:\n"
            "                        CAN DEADLOCK, demo only)                       (default: ordered)\n"
            "  --audit               auditor thread takes consistent snapshots while transfers run\n"
            "  --audit-us U          snapshot period of the auditor in us, 0..%ld (default: 1000)\n"
            "  --deadlock-timeout S  watchdog: report a suspected deadlock after S seconds and exit 1;\n"
            "                        0 = off. DETECTION ONLY. (default: 0 ordered, 5 naive)\n"
            "  --dump-proposals TID  print the proposal list of thread TID (rep 0; not with --csv; X <= %ld)\n"
            "  --seed S              base seed of the per-thread PRNGs (same in every rep) (default: 1)\n"
            "  --reps R              timed repetitions, prints R lines              (default: 1)\n"
            "  --csv                 print only CSV lines: prog,variant,threads,param1,param2,param3,rep,wall_s,cpu_s,ok\n"
            "                        bank,ordered|naive,T,A,X,b=B;m=M;audit=0|1,...\n"
            "  --help                show this help\n"
            "\n"
            "Exit codes: 0 = all checks passed, 1 = check failed or deadlock detected, 2 = usage error.\n",
            prog, MAX_ACCOUNTS, MAX_INITIAL, MAX_THREADS, MAX_TRANSFERS, MAX_AUDIT_US, MAX_DUMP);
}

static int parse_args(int argc, char **argv, struct config *cfg)
{
    static const struct option opts[] = {
        { "accounts",         required_argument, NULL, 'A' },
        { "initial",          required_argument, NULL, 'B' },
        { "threads",          required_argument, NULL, 't' },
        { "transfers",        required_argument, NULL, 'X' },
        { "max-amount",       required_argument, NULL, 'M' },
        { "lock-order",       required_argument, NULL, 'o' },
        { "audit",            no_argument,       NULL, 'a' },
        { "audit-us",         required_argument, NULL, 'u' },
        { "deadlock-timeout", required_argument, NULL, 'w' },
        { "dump-proposals",   required_argument, NULL, 'd' },
        { "seed",             required_argument, NULL, 's' },
        { "reps",             required_argument, NULL, 'r' },
        { "csv",              no_argument,       NULL, 'c' },
        { "help",             no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    long v;
    double d;
    int c;
    bool timeout_given = false;
    *cfg = (struct config){ .accounts = 16, .initial = 1000, .transfers = 100000, .max_amount = 500,
                            .threads = 4, .order = LOCK_ORDERED, .audit = false, .audit_us = 1000,
                            .deadlock_timeout = 0, .dump_tid = -1, .seed = 1, .reps = 1, .csv = false };

    opterr = 0;
    while ((c = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        switch (c) {
        case 'A':
            if (!parse_long(optarg, 2, MAX_ACCOUNTS, &v)) {
                fprintf(stderr, "error: --accounts must be in 2..%ld\n", MAX_ACCOUNTS);
                return EXIT_USAGE;
            }
            cfg->accounts = (int)v;
            break;
        case 'B':
            if (!parse_long(optarg, 0, MAX_INITIAL, &v)) {
                fprintf(stderr, "error: --initial must be in 0..%ld\n", MAX_INITIAL);
                return EXIT_USAGE;
            }
            cfg->initial = v;
            break;
        case 't':
            if (!parse_long(optarg, 1, MAX_THREADS, &v)) {
                fprintf(stderr, "error: --threads must be in 1..%ld\n", MAX_THREADS);
                return EXIT_USAGE;
            }
            cfg->threads = (int)v;
            break;
        case 'X':
            if (!parse_long(optarg, 1, MAX_TRANSFERS, &v)) {
                fprintf(stderr, "error: --transfers must be in 1..%ld\n", MAX_TRANSFERS);
                return EXIT_USAGE;
            }
            cfg->transfers = v;
            break;
        case 'M':
            if (!parse_long(optarg, 1, MAX_AMOUNT, &v)) {
                fprintf(stderr, "error: --max-amount must be in 1..%ld\n", MAX_AMOUNT);
                return EXIT_USAGE;
            }
            cfg->max_amount = v;
            break;
        case 'o':
            if (strcmp(optarg, "ordered") == 0) {
                cfg->order = LOCK_ORDERED;
            } else if (strcmp(optarg, "naive") == 0) {
                cfg->order = LOCK_NAIVE;
            } else {
                fprintf(stderr, "error: --lock-order must be ordered or naive\n");
                return EXIT_USAGE;
            }
            break;
        case 'a':
            cfg->audit = true;
            break;
        case 'u':
            if (!parse_long(optarg, 0, MAX_AUDIT_US, &v)) {
                fprintf(stderr, "error: --audit-us must be in 0..%ld\n", MAX_AUDIT_US);
                return EXIT_USAGE;
            }
            cfg->audit_us = v;
            break;
        case 'w':
            if (!parse_double(optarg, 0.0, 86400.0, &d)) {
                fprintf(stderr, "error: --deadlock-timeout must be in 0..86400 seconds\n");
                return EXIT_USAGE;
            }
            cfg->deadlock_timeout = d;
            timeout_given = true;
            break;
        case 'd':
            if (!parse_long(optarg, 0, MAX_THREADS - 1, &v)) {
                fprintf(stderr, "error: --dump-proposals must be a thread id in 0..%ld\n", MAX_THREADS - 1);
                return EXIT_USAGE;
            }
            cfg->dump_tid = (int)v;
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
    if (!timeout_given && cfg->order == LOCK_NAIVE)
        cfg->deadlock_timeout = 5.0; /* the naive demo must never hang forever by default */
    if (cfg->dump_tid >= 0) {
        if (cfg->csv) {
            fprintf(stderr, "error: --dump-proposals cannot be combined with --csv\n");
            return EXIT_USAGE;
        }
        if (cfg->dump_tid >= cfg->threads) {
            fprintf(stderr, "error: --dump-proposals TID must be < --threads\n");
            return EXIT_USAGE;
        }
        if (cfg->transfers > MAX_DUMP) {
            fprintf(stderr, "error: --dump-proposals needs --transfers <= %ld\n", MAX_DUMP);
            return EXIT_USAGE;
        }
    }
    return EXIT_OK;
}

int main(int argc, char **argv)
{
    struct config cfg;
    int rc = parse_args(argc, argv, &cfg);
    if (rc != EXIT_OK)
        return rc;

    const char *order = cfg.order == LOCK_NAIVE ? "naive" : "ordered";
    bool all_ok = true;
    for (int rep = 0; rep < cfg.reps; rep++) {
        struct result r;
        run_once(&cfg, rep, &r);

        /* Output only after the timed region. */
        if (cfg.csv) {
            printf("bank,%s,%d,%d,%ld,b=%ld;m=%ld;audit=%d,%d,%.9f,%.9f,%d\n", order, cfg.threads, cfg.accounts,
                   cfg.transfers, cfg.initial, cfg.max_amount, cfg.audit ? 1 : 0, rep, r.wall_s, r.cpu_s,
                   r.pass ? 1 : 0);
        } else {
            printf("bank order=%s A=%d B=%ld T=%d X=%ld M=%ld audit=%s rep=%d: sum=%ld expected=%ld "
                   "min_balance=%ld lowest_ever=%ld ok=%ld rejected=%ld proposals=%ld expected_proposals=%ld "
                   "snapshots=%ld bad_snapshots=%ld replay=%s wall=%.6f s cpu=%.6f s -> %s\n",
                   order, cfg.accounts, cfg.initial, cfg.threads, cfg.transfers, cfg.max_amount,
                   cfg.audit ? "on" : "off", rep, r.sum, r.expected_sum, r.min_balance, r.lowest_ever, r.ok, r.rejected,
                   r.ok + r.rejected, (long)cfg.threads * cfg.transfers, r.snapshots, r.bad_snapshots,
                   !r.replay_checked ? "n/a" : r.replay_ok ? "match" : "MISMATCH", r.wall_s, r.cpu_s,
                   r.pass ? "OK" : "FAIL");
        }
        /* Flush per rep: a later watchdog or fatal error ends the process with _exit. */
        if (fflush(stdout) != 0)
            return EXIT_CHECK_FAILED;
        if (!r.pass)
            all_ok = false;
    }
    return all_ok ? EXIT_OK : EXIT_CHECK_FAILED;
}
