/*
 * buffer.c – Aufgabe 2 driver: P producers and K consumers share one bounded buffer (bounded_buffer.h).
 *
 * Protocol of one repetition:
 *   main: create K consumers and P producers; they park at a start gate.
 *         read clocks, open the gate                              ---- timed region begins
 *         join all producers  -> every item has been put (bb_put returned)
 *         bb_close            -> consumers drain the rest, then get BB_CLOSED
 *         join all consumers, read clocks                         ---- timed region ends
 *         verify (below), print one line.
 *   producer p (0 <= p < P): puts the ids p*M + 0, p*M + 1, ..., p*M + M-1 in this order.
 *   consumer:  calls bb_get until BB_CLOSED and records every id in a PRIVATE array.
 *
 * Why close after joining the producers: then every bb_put has finished before closed becomes true,
 * so no producer can be rejected (each put must return BB_OK; checked), and the consumers end only
 * after all P*M items were stored and handed out.
 *
 * Shared data:
 *   bb          – the bounded buffer, protected by its own mutex (see bounded_buffer.h).
 *   gate        – start gate, protected by its own mutex (common.h).
 *   cfg values  – read-only while workers run.
 *   struct producer / struct consumer – written only by "their" thread while it runs, read by main
 *               only after pthread_join (join gives happens-before). In the hot loops the threads
 *               keep their counters in local variables and store them once at the end, so neighbouring
 *               array elements are not written concurrently (no false sharing in the loop).
 *
 * Verification (after the timed region, single-threaded):
 *   - every bb_put returned BB_OK (no producer was rejected);
 *   - total number of consumed ids == P*M, every id in [0, P*M) and seen exactly once
 *     (no loss, no duplicate);
 *   - FIFO per producer: within the sequence of ONE consumer, the ids of one producer are strictly
 *     increasing. (Holds for any K: gets are serialized by the mutex and the buffer is FIFO, so if a
 *     consumer got id b of producer p, every earlier id a < b of p had already been dequeued before.
 *     With K = 1 this is exactly "the items of one producer arrive in order".)
 *   - no consumer ended early: a consumer that got BB_CLOSED checks bb_is_closed() == true;
 *   - defined behaviour after close: bb_put on the closed buffer returns BB_CLOSED, bb_get on the
 *     closed and empty buffer returns BB_CLOSED.
 *
 * --jitter-us J: each put / get is preceded / followed by a random 0..J µs nanosleep. WORK SIMULATION
 * ONLY (different, changing speeds); correctness never depends on it.
 *
 * --selftest: deterministic tests of the close semantics (put after close, consumers blocked on an
 * empty buffer, producers blocked on a full buffer, draining after close).
 */
#include "bounded_buffer.h"
#include "common.h"

#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_THREADS     1024L     /* per role (producers, consumers) */
#define MAX_CAPACITY    1000000L
#define MAX_TOTAL_ITEMS 10000000L /* P*M: bounds the memory of the verification arrays */
#define MAX_JITTER_US   1000000L

struct config {
    long capacity;
    int producers;
    int consumers;
    long items; /* M, per producer */
    long jitter_us;
    uint64_t seed;
    int reps;
    bool csv;
    bool selftest;
};

/* Shared by all workers of one repetition. */
struct shared {
    struct bounded_buffer bb;
    struct start_gate gate;
    long items;     /* M, read-only */
    long jitter_ns; /* read-only */
};

struct producer {
    pthread_t tid;
    struct shared *s;
    int id;
    uint64_t rng;  /* private PRNG state */
    long rejected; /* number of puts that returned BB_CLOSED (must be 0) */
};

struct consumer {
    pthread_t tid;
    struct shared *s;
    uint64_t rng;
    bb_item *ids; /* private record of every consumed id, in consumption order */
    size_t n;
    size_t cap;
    bool ended_early; /* got BB_CLOSED although the buffer was not closed yet (must be false) */
};

/* WORK SIMULATION ONLY: random 0..max_ns nanoseconds. */
static void jitter(uint64_t *rng, long max_ns)
{
    if (max_ns > 0)
        simulate_work_ns((long)rng_below(rng, (uint64_t)max_ns + 1));
}

static void *producer_main(void *arg)
{
    struct producer *p = arg;
    struct shared *s = p->s;
    const long m = s->items;
    uint64_t rng = p->rng;
    long rejected = 0;

    gate_wait(&s->gate);
    for (long i = 0; i < m; i++) {
        jitter(&rng, s->jitter_ns); /* "produce" the item */
        if (bb_put(&s->bb, (bb_item)p->id * m + i) != BB_OK)
            rejected++; /* must not happen: close only after all producers were joined */
    }
    p->rejected = rejected; /* read by main after join */
    return NULL;
}

static void *consumer_main(void *arg)
{
    struct consumer *c = arg;
    struct shared *s = c->s;
    uint64_t rng = c->rng;
    bb_item *ids = c->ids;
    size_t n = 0, cap = c->cap;
    bb_item x;

    gate_wait(&s->gate);
    while (bb_get(&s->bb, &x) == BB_OK) { /* BB_CLOSED = closed and drained -> done */
        if (n == cap) {
            cap *= 2; /* private array, rarely grows (initial size is twice the fair share) */
            ids = xrealloc(ids, cap * sizeof *ids);
        }
        ids[n++] = x;
        jitter(&rng, s->jitter_ns); /* "consume" the item */
    }
    /* BB_CLOSED is only allowed after close (closed never goes back to false, I3). A consumer that
     * stops while the buffer is still open would be a bug (e.g. `if` instead of `while` in bb_get). */
    c->ended_early = !bb_is_closed(&s->bb);
    c->ids = ids; /* read by main after join */
    c->n = n;
    c->cap = cap;
    return NULL;
}

struct result {
    double wall_s, cpu_s;
    long rejected;         /* puts that returned BB_CLOSED during the run */
    long consumed;         /* total ids received */
    long missing;          /* ids never received */
    long duplicates;       /* extra receptions of an id */
    long out_of_range;     /* ids outside [0, P*M) */
    long fifo_violations;  /* per consumer and producer: id not larger than the previous one */
    long early_ends;       /* consumers that got BB_CLOSED before bb_close */
    bool put_after_close_rejected;
    bool get_after_close_closed;
    unsigned long waits_not_full, waits_not_empty;
    bool ok;
};

static void run_once(const struct config *cfg, int rep, struct result *res)
{
    const int P = cfg->producers, K = cfg->consumers;
    const long total = (long)P * cfg->items;

    struct shared s;
    bb_init(&s.bb, (size_t)cfg->capacity);
    gate_init(&s.gate, P + K);
    s.items = cfg->items;
    s.jitter_ns = cfg->jitter_us * 1000;

    struct producer *prod = xcalloc((size_t)P, sizeof *prod);
    struct consumer *cons = xcalloc((size_t)K, sizeof *cons);
    /* Different reps get different jitter streams; thread ids: consumers 0..K-1, producers K..K+P-1. */
    const uint64_t base = cfg->seed + (uint64_t)rep * UINT64_C(0x100000001B3);

    for (int k = 0; k < K; k++) {
        cons[k].s = &s;
        cons[k].rng = rng_seed_for_thread(base, k);
        cons[k].cap = (size_t)(2 * (total / K) + 16); /* allocated before the timed region */
        cons[k].ids = xmalloc(cons[k].cap * sizeof *cons[k].ids);
        CHECK_PT(pthread_create(&cons[k].tid, NULL, consumer_main, &cons[k]));
    }
    for (int p = 0; p < P; p++) {
        prod[p].s = &s;
        prod[p].id = p;
        prod[p].rng = rng_seed_for_thread(base, K + p);
        CHECK_PT(pthread_create(&prod[p].tid, NULL, producer_main, &prod[p]));
    }

    gate_await_ready(&s.gate); /* all P+K workers exist and are parked */

    /* ---- timed region begins ---- */
    double w0 = now_wall();
    double c0 = now_cpu();
    gate_open(&s.gate);
    for (int p = 0; p < P; p++)
        CHECK_PT(pthread_join(prod[p].tid, NULL));
    bb_close(&s.bb); /* all items are in (or through) the buffer: let consumers drain and finish */
    for (int k = 0; k < K; k++)
        CHECK_PT(pthread_join(cons[k].tid, NULL));
    double w1 = now_wall();
    double c1 = now_cpu();
    /* ---- timed region ends ---- */

    *res = (struct result){ .wall_s = w1 - w0, .cpu_s = c1 - c0 };

    /* Verification. All workers are joined, so their writes happen-before these reads. */
    for (int p = 0; p < P; p++)
        res->rejected += prod[p].rejected;
    for (int k = 0; k < K; k++)
        res->early_ends += cons[k].ended_early ? 1 : 0;

    unsigned char *seen = xcalloc((size_t)total, 1); /* saturating per-id reception counter */
    bb_item *last = xmalloc((size_t)P * sizeof *last); /* last id per producer, per consumer */
    for (int k = 0; k < K; k++) {
        for (int p = 0; p < P; p++)
            last[p] = -1;
        for (size_t i = 0; i < cons[k].n; i++) {
            bb_item id = cons[k].ids[i];
            res->consumed++;
            if (id < 0 || id >= total) {
                res->out_of_range++;
                continue;
            }
            if (seen[id] < 255)
                seen[id]++;
            int p = (int)(id / cfg->items);
            if (id <= last[p])
                res->fifo_violations++;
            last[p] = id;
        }
    }
    for (long id = 0; id < total; id++) {
        if (seen[id] == 0)
            res->missing++;
        else if (seen[id] > 1)
            res->duplicates += seen[id] - 1;
    }
    free(last);
    free(seen);

    /* Defined behaviour after close (buffer is closed and drained now). */
    bb_item dummy = 0;
    res->put_after_close_rejected = (bb_put(&s.bb, 4242) == BB_CLOSED);
    res->get_after_close_closed = (bb_get(&s.bb, &dummy) == BB_CLOSED);
    bb_wait_stats(&s.bb, &res->waits_not_full, &res->waits_not_empty);

    res->ok = res->rejected == 0 && res->consumed == total && res->missing == 0 && res->duplicates == 0 &&
              res->out_of_range == 0 && res->fifo_violations == 0 && res->early_ends == 0 &&
              res->put_after_close_rejected && res->get_after_close_closed;

    for (int k = 0; k < K; k++)
        free(cons[k].ids);
    free(cons);
    free(prod);
    gate_destroy(&s.gate);
    bb_destroy(&s.bb);
}

/* ------------------------------------------------------------------------------- selftest ---- */

static int st_fails = 0;
static void st_check(bool cond, const char *name)
{
    printf("%s %s\n", cond ? "PASS" : "FAIL", name);
    if (!cond)
        st_fails++;
}

struct st_arg {
    pthread_t tid;
    struct bounded_buffer *bb;
    struct start_gate *gate;
    bb_item item;              /* producer: item to put */
    enum bb_status status;     /* result of the single operation */
    bb_item got[16];           /* drainer: items received */
    int ngot;
};

static void *st_one_put(void *arg)
{
    struct st_arg *a = arg;
    gate_wait(a->gate);
    a->status = bb_put(a->bb, a->item);
    return NULL;
}

static void *st_one_get(void *arg)
{
    struct st_arg *a = arg;
    bb_item x = -1;
    gate_wait(a->gate);
    a->status = bb_get(a->bb, &x);
    return NULL;
}

static void *st_drain(void *arg)
{
    struct st_arg *a = arg;
    bb_item x;
    gate_wait(a->gate);
    while (a->ngot < 16 && bb_get(a->bb, &x) == BB_OK)
        a->got[a->ngot++] = x;
    return NULL;
}

/* Start n threads running fn, open the gate, call bb_close, join. Returns the number of threads
 * that had entered pthread_cond_wait before the close (coverage info only). */
static unsigned long st_close_race(struct bounded_buffer *bb, struct st_arg *a, int n, void *(*fn)(void *))
{
    struct start_gate gate;
    unsigned long wf0, we0, wf1, we1;
    gate_init(&gate, n);
    bb_wait_stats(bb, &wf0, &we0);
    for (int i = 0; i < n; i++) {
        a[i].bb = bb;
        a[i].gate = &gate;
        CHECK_PT(pthread_create(&a[i].tid, NULL, fn, &a[i]));
    }
    gate_await_ready(&gate);
    gate_open(&gate);
    bb_close(bb); /* may happen before or after the threads block: both orders must give the same result */
    for (int i = 0; i < n; i++)
        CHECK_PT(pthread_join(a[i].tid, NULL));
    gate_destroy(&gate);
    bb_wait_stats(bb, &wf1, &we1);
    return (wf1 - wf0) + (we1 - we0);
}

static int selftest(void)
{
    struct bounded_buffer bb;
    bb_item x = -1;
    enum { ITER = 300, NT = 4 };

    /* S1: sequential semantics: FIFO, put after close rejected, drain after close, then BB_CLOSED. */
    bb_init(&bb, 2);
    bool fifo = bb_put(&bb, 10) == BB_OK && bb_put(&bb, 11) == BB_OK;
    bb_close(&bb);
    st_check(fifo, "S1 put into open buffer returns BB_OK");
    st_check(bb_put(&bb, 12) == BB_CLOSED, "S1 put after close returns BB_CLOSED");
    st_check(bb.count == 2, "S1 rejected item is not stored");
    st_check(bb_get(&bb, &x) == BB_OK && x == 10, "S1 drain after close: first item 10 (FIFO)");
    st_check(bb_get(&bb, &x) == BB_OK && x == 11, "S1 drain after close: second item 11 (FIFO)");
    st_check(bb_get(&bb, &x) == BB_CLOSED, "S1 get on closed+empty returns BB_CLOSED");
    st_check(bb_get(&bb, &x) == BB_CLOSED, "S1 get on closed+empty stays BB_CLOSED");
    bb_close(&bb); /* idempotent */
    st_check(bb_put(&bb, 13) == BB_CLOSED, "S1 second close is harmless");
    bb_destroy(&bb);

    /* S1b: FIFO across the ring wrap-around (head/tail modulo C), C = 3. */
    bb_init(&bb, 3);
    bool wrap2 = true;
    bb_item next_in = 0, next_out = 0;
    for (int round = 0; round < 20; round++) {
        while (bb.count < 3) /* fill up (1 or 3 puts), so tail wraps around */
            if (bb_put(&bb, next_in++) != BB_OK)
                wrap2 = false;
        for (int j = 0; j < 2; j++) /* take two, so head wraps around */
            if (bb_get(&bb, &x) != BB_OK || x != next_out++)
                wrap2 = false;
    }
    bb_destroy(&bb);
    st_check(wrap2, "S1 FIFO order across ring wrap-around (C=3)");

    /* S2: consumers waiting on an EMPTY buffer must all return BB_CLOSED after close (needs broadcast). */
    bool s2 = true;
    unsigned long s2_blocked = 0;
    for (int it = 0; it < ITER; it++) {
        struct st_arg a[NT] = { 0 };
        bb_init(&bb, 1);
        s2_blocked += st_close_race(&bb, a, NT, st_one_get);
        for (int i = 0; i < NT; i++)
            s2 = s2 && a[i].status == BB_CLOSED;
        bb_destroy(&bb);
    }
    st_check(s2, "S2 all consumers on an empty buffer return BB_CLOSED after close");
    printf("INFO S2 coverage: %lu of %d consumer calls were blocked in pthread_cond_wait when close came\n",
           s2_blocked, ITER * NT);

    /* S3: producers waiting on a FULL buffer must all return BB_CLOSED after close; the item stored
     * before close is still drained exactly once. */
    bool s3 = true;
    unsigned long s3_blocked = 0;
    for (int it = 0; it < ITER; it++) {
        struct st_arg a[NT] = { 0 };
        bb_init(&bb, 1);
        s3 = s3 && bb_put(&bb, 7) == BB_OK; /* now full */
        for (int i = 0; i < NT; i++)
            a[i].item = 100 + i;
        s3_blocked += st_close_race(&bb, a, NT, st_one_put);
        for (int i = 0; i < NT; i++)
            s3 = s3 && a[i].status == BB_CLOSED;
        s3 = s3 && bb_get(&bb, &x) == BB_OK && x == 7 && bb_get(&bb, &x) == BB_CLOSED;
        bb_destroy(&bb);
    }
    st_check(s3, "S3 all producers on a full buffer return BB_CLOSED after close; old item drained once");
    printf("INFO S3 coverage: %lu of %d producer calls were blocked in pthread_cond_wait when close came\n",
           s3_blocked, ITER * NT);

    /* S4: items stored before close are drained by concurrent consumers, each exactly once. */
    bool s4 = true;
    for (int it = 0; it < ITER; it++) {
        struct st_arg a[NT] = { 0 };
        int count[8] = { 0 };
        bb_init(&bb, 8);
        for (bb_item i = 0; i < 8; i++)
            s4 = s4 && bb_put(&bb, i) == BB_OK;
        st_close_race(&bb, a, NT, st_drain);
        for (int i = 0; i < NT; i++)
            for (int j = 0; j < a[i].ngot; j++) {
                if (a[i].got[j] < 0 || a[i].got[j] >= 8)
                    s4 = false;
                else
                    count[a[i].got[j]]++;
            }
        for (int i = 0; i < 8; i++)
            s4 = s4 && count[i] == 1;
        bb_destroy(&bb);
    }
    st_check(s4, "S4 items stored before close are drained by concurrent consumers exactly once");

    printf("selftest: %s\n", st_fails == 0 ? "OK" : "FAIL");
    if (fflush(stdout) != 0)
        return EXIT_CHECK_FAILED;
    return st_fails == 0 ? EXIT_OK : EXIT_CHECK_FAILED;
}

/* ---------------------------------------------------------------------------------- CLI ---- */

static void usage(FILE *out, const char *prog)
{
    fprintf(out,
            "Usage: %s [options]\n"
            "Aufgabe 2: P producers put M unique ids each into a bounded FIFO buffer of capacity C;\n"
            "K consumers take them until the buffer is closed and drained. Checks: every id exactly once,\n"
            "FIFO per producer, no rejected put before close, put after close returns BB_CLOSED.\n"
            "\n"
            "  --capacity C   buffer capacity, 1..%ld                 (default: 4)\n"
            "  --producers P  producer threads, 1..%ld                  (default: 4)\n"
            "  --consumers K  consumer threads, 1..%ld                  (default: 4)\n"
            "  --threads T    shorthand for --producers T --consumers T (explicit P/K win)\n"
            "  --items M      items per producer, 1..; P*M <= %ld (default: 10000)\n"
            "  --jitter-us J  random 0..J us sleep per put/get (WORK SIMULATION ONLY) (default: 0)\n"
            "  --seed S       seed of the per-thread jitter PRNG          (default: 1)\n"
            "  --reps R       timed repetitions, prints R lines           (default: 1)\n"
            "  --csv          print only CSV lines: prog,variant,threads,param1,param2,param3,rep,wall_s,cpu_s,ok\n"
            "                 buffer,cond,P+K,C,p=P;k=K,m=M;j=J,...\n"
            "  --selftest     run the close-semantics self tests and exit\n"
            "  --help         show this help\n"
            "\n"
            "Exit codes: 0 = all checks passed, 1 = check failed, 2 = usage error.\n",
            prog, MAX_CAPACITY, MAX_THREADS, MAX_THREADS, MAX_TOTAL_ITEMS);
}

static int parse_args(int argc, char **argv, struct config *cfg)
{
    static const struct option opts[] = {
        { "capacity",  required_argument, NULL, 'C' },
        { "producers", required_argument, NULL, 'P' },
        { "consumers", required_argument, NULL, 'K' },
        { "threads",   required_argument, NULL, 't' },
        { "items",     required_argument, NULL, 'M' },
        { "jitter-us", required_argument, NULL, 'j' },
        { "seed",      required_argument, NULL, 's' },
        { "reps",      required_argument, NULL, 'r' },
        { "csv",       no_argument,       NULL, 'c' },
        { "selftest",  no_argument,       NULL, 'S' },
        { "help",      no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    long v;
    int c;
    long threads = -1, producers = -1, consumers = -1;
    *cfg = (struct config){ .capacity = 4, .producers = 4, .consumers = 4, .items = 10000, .jitter_us = 0,
                            .seed = 1, .reps = 1, .csv = false, .selftest = false };

    opterr = 0;
    while ((c = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        switch (c) {
        case 'C':
            if (!parse_long(optarg, 1, MAX_CAPACITY, &v)) {
                fprintf(stderr, "error: --capacity must be in 1..%ld\n", MAX_CAPACITY);
                return EXIT_USAGE;
            }
            cfg->capacity = v;
            break;
        case 'P':
        case 'K':
        case 't':
            if (!parse_long(optarg, 1, MAX_THREADS, &v)) {
                fprintf(stderr, "error: --%s must be in 1..%ld\n",
                        c == 'P' ? "producers" : c == 'K' ? "consumers" : "threads", MAX_THREADS);
                return EXIT_USAGE;
            }
            if (c == 'P')
                producers = v;
            else if (c == 'K')
                consumers = v;
            else
                threads = v;
            break;
        case 'M':
            if (!parse_long(optarg, 1, MAX_TOTAL_ITEMS, &v)) {
                fprintf(stderr, "error: --items must be in 1..%ld\n", MAX_TOTAL_ITEMS);
                return EXIT_USAGE;
            }
            cfg->items = v;
            break;
        case 'j':
            if (!parse_long(optarg, 0, MAX_JITTER_US, &v)) {
                fprintf(stderr, "error: --jitter-us must be in 0..%ld\n", MAX_JITTER_US);
                return EXIT_USAGE;
            }
            cfg->jitter_us = v;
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
        case 'S':
            cfg->selftest = true;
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
    /* --threads sets both roles; an explicit --producers / --consumers wins regardless of order. */
    if (threads > 0)
        cfg->producers = cfg->consumers = (int)threads;
    if (producers > 0)
        cfg->producers = (int)producers;
    if (consumers > 0)
        cfg->consumers = (int)consumers;
    if ((long)cfg->producers * cfg->items > MAX_TOTAL_ITEMS) {
        fprintf(stderr, "error: producers * items must be <= %ld\n", MAX_TOTAL_ITEMS);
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
    if (cfg.selftest)
        return selftest();

    const long total = (long)cfg.producers * cfg.items;
    bool all_ok = true;
    for (int rep = 0; rep < cfg.reps; rep++) {
        struct result r;
        run_once(&cfg, rep, &r);

        /* Output only after the timed region. */
        if (cfg.csv) {
            printf("buffer,cond,%d,%ld,p=%d;k=%d,m=%ld;j=%ld,%d,%.9f,%.9f,%d\n", cfg.producers + cfg.consumers,
                   cfg.capacity, cfg.producers, cfg.consumers, cfg.items, cfg.jitter_us, rep, r.wall_s, r.cpu_s,
                   r.ok ? 1 : 0);
        } else {
            printf("buffer C=%ld P=%d K=%d M=%ld jitter=%ldus rep=%d: expected=%ld consumed=%ld missing=%ld "
                   "duplicates=%ld out_of_range=%ld fifo_violations=%ld early_ends=%ld rejected_puts=%ld "
                   "put_after_close=%s get_after_close=%s waits(not_full=%lu not_empty=%lu) "
                   "wall=%.6f s cpu=%.6f s -> %s\n",
                   cfg.capacity, cfg.producers, cfg.consumers, cfg.items, cfg.jitter_us, rep, total, r.consumed,
                   r.missing, r.duplicates, r.out_of_range, r.fifo_violations, r.early_ends, r.rejected,
                   r.put_after_close_rejected ? "BB_CLOSED" : "ACCEPTED(!)",
                   r.get_after_close_closed ? "BB_CLOSED" : "ITEM(!)", r.waits_not_full, r.waits_not_empty,
                   r.wall_s, r.cpu_s, r.ok ? "OK" : "FAIL");
        }
        /* Flush per rep: a later fatal error ends the process with _exit, which skips stdio buffers. */
        if (fflush(stdout) != 0)
            return EXIT_CHECK_FAILED;
        if (!r.ok)
            all_ok = false;
    }
    return all_ok ? EXIT_OK : EXIT_CHECK_FAILED;
}
