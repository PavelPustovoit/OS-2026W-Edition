/*
 * common.c – implementation of the helpers declared in common.h.
 * No atomics, no busy waiting: all waiting is pthread_cond_wait in a while loop.
 */
#include "common.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

_Noreturn void die_pt(const char *call, int rc, const char *file, int line)
{
    fprintf(stderr, "%s:%d: %s failed: %s\n", file, line, call, strerror(rc));
    /* _exit, not exit: this may run in a worker while other threads run, and exit() is not safe to
     * call concurrently (atexit handlers, stdio flush). stderr is unbuffered, so the message is out. */
    _exit(EXIT_CHECK_FAILED);
}

_Noreturn void die_errno(const char *what, const char *file, int line)
{
    fprintf(stderr, "%s:%d: %s failed: %s\n", file, line, what, strerror(errno));
    _exit(EXIT_CHECK_FAILED); /* see die_pt */
}

void *xmalloc_at(size_t size, const char *file, int line)
{
    void *p = malloc(size ? size : 1); /* malloc(0) may legally return NULL */
    if (p == NULL)
        die_errno("malloc", file, line);
    return p;
}

void *xcalloc_at(size_t nmemb, size_t size, const char *file, int line)
{
    void *p = calloc(nmemb ? nmemb : 1, size ? size : 1);
    if (p == NULL)
        die_errno("calloc", file, line); /* calloc also checks nmemb*size for overflow */
    return p;
}

void *xrealloc_at(void *ptr, size_t size, const char *file, int line)
{
    void *p = realloc(ptr, size ? size : 1);
    if (p == NULL)
        die_errno("realloc", file, line); /* the old block is still valid, but we abort anyway */
    return p;
}

void *xaligned_alloc_at(size_t align, size_t nmemb, size_t size, const char *file, int line)
{
    if (nmemb != 0 && size > ((size_t)-1 - align) / nmemb) {
        errno = ENOMEM; /* nmemb * size (+ rounding) would overflow */
        die_errno("aligned_alloc", file, line);
    }
    size_t bytes = nmemb * size;
    bytes = (bytes + align - 1) / align * align; /* C11: size must be a multiple of the alignment */
    void *p = aligned_alloc(align, bytes ? bytes : align);
    if (p == NULL)
        die_errno("aligned_alloc", file, line);
    return p;
}

static double read_clock(clockid_t id, const char *what)
{
    struct timespec ts;
    if (clock_gettime(id, &ts) != 0)
        die_errno(what, __FILE__, __LINE__);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

double now_wall(void) { return read_clock(CLOCK_MONOTONIC, "clock_gettime(CLOCK_MONOTONIC)"); }
double now_cpu(void)  { return read_clock(CLOCK_PROCESS_CPUTIME_ID, "clock_gettime(CLOCK_PROCESS_CPUTIME_ID)"); }

bool parse_long(const char *s, long min, long max, long *out)
{
    if (s == NULL || *s == '\0')
        return false;
    /* Decimal only: reject hex (strtod would accept "0x10") and leading whitespace. */
    if (isspace((unsigned char)s[0]) || strpbrk(s, "xX") != NULL)
        return false;
    char *end = NULL;
    errno = 0;
    double as_double = 0.0;
    long v = strtol(s, &end, 10);
    if (*end != '\0') {
        /* Allow scientific notation like 1e6 for convenience, but only if it is an exact integer. */
        errno = 0;
        as_double = strtod(s, &end);
        if (errno != 0 || *end != '\0' || !(as_double >= (double)min && as_double <= (double)max) ||
            as_double != (double)(long)as_double)
            return false;
        v = (long)as_double;
    } else if (errno != 0) {
        return false;
    }
    if (v < min || v > max)
        return false;
    *out = v;
    return true;
}

bool parse_double(const char *s, double min, double max, double *out)
{
    if (s == NULL || *s == '\0')
        return false;
    char *end = NULL;
    errno = 0;
    double v = strtod(s, &end);
    if (errno != 0 || *end != '\0' || !(v >= min && v <= max)) /* also rejects NaN */
        return false;
    *out = v;
    return true;
}

long nproc_online(void)
{
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? n : 1;
}

void simulate_work_ns(long ns)
{
    /* WORK SIMULATION ONLY: makes a thread slower. Correctness never depends on this sleep. */
    if (ns <= 0)
        return;
    struct timespec req = { .tv_sec = ns / 1000000000L, .tv_nsec = ns % 1000000000L };
    struct timespec rem;
    while (nanosleep(&req, &rem) != 0) {
        if (errno != EINTR)
            die_errno("nanosleep", __FILE__, __LINE__);
        req = rem; /* interrupted by a signal: sleep the rest */
    }
}

uint64_t rng_seed_for_thread(uint64_t base_seed, int tid)
{
    /* PLAN §6 A3: seed = base ^ (golden ratio constant * (tid + 1)). xorshift needs a non-zero state. */
    uint64_t s = base_seed ^ (UINT64_C(0x9E3779B97F4A7C15) * (uint64_t)(tid + 1));
    return s != 0 ? s : UINT64_C(0x2545F4914F6CDD1D);
}

uint64_t rng_next(uint64_t *state)
{
    /* xorshift64* (Vigna). The state belongs to one thread only, so no synchronization is needed. */
    uint64_t x = *state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return x * UINT64_C(0x2545F4914F6CDD1D);
}

uint64_t rng_below(uint64_t *state, uint64_t bound)
{
    /* Modulo bias is negligible for the small bounds used here (bound << 2^64). */
    return rng_next(state) % bound;
}

/* ---------------------------------------------------------------- start gate ---- */

void gate_init(struct start_gate *g, int expected)
{
    CHECK_PT(pthread_mutex_init(&g->m, NULL));
    CHECK_PT(pthread_cond_init(&g->all_ready, NULL));
    CHECK_PT(pthread_cond_init(&g->opened, NULL));
    g->expected = expected;
    g->ready = 0;
    g->open = false;
}

void gate_wait(struct start_gate *g)
{
    CHECK_PT(pthread_mutex_lock(&g->m));
    g->ready++;
    if (g->ready == g->expected)
        CHECK_PT(pthread_cond_signal(&g->all_ready)); /* only main waits on all_ready */
    while (!g->open)
        CHECK_PT(pthread_cond_wait(&g->opened, &g->m));
    CHECK_PT(pthread_mutex_unlock(&g->m));
}

void gate_await_ready(struct start_gate *g)
{
    CHECK_PT(pthread_mutex_lock(&g->m));
    while (g->ready < g->expected)
        CHECK_PT(pthread_cond_wait(&g->all_ready, &g->m));
    CHECK_PT(pthread_mutex_unlock(&g->m));
}

void gate_open(struct start_gate *g)
{
    CHECK_PT(pthread_mutex_lock(&g->m));
    g->open = true;
    CHECK_PT(pthread_cond_broadcast(&g->opened)); /* every parked worker must leave */
    CHECK_PT(pthread_mutex_unlock(&g->m));
}

void gate_destroy(struct start_gate *g)
{
    CHECK_PT(pthread_cond_destroy(&g->opened));
    CHECK_PT(pthread_cond_destroy(&g->all_ready));
    CHECK_PT(pthread_mutex_destroy(&g->m));
}
