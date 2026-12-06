/*
 * grid_race_control.c – NEGATIVE CONTROL for tests/run_sanitizers.sh (not part of the submission programs).
 *
 * The grid loop of src/grid.c with barrier #2 deliberately REMOVED:
 *     compute own rows -> barrier_wait -> thread 0: cur = 1 - cur -> (no second barrier)
 * INTENDED DATA RACE: thread 0 writes `cur` after the barrier while the other threads already read it
 * for the next iteration (and may then write into the buffer that slower threads still read).
 * TSan, Helgrind and DRD must report it. It shows that the tools really observe `cur` and the grids,
 * so their silence on `grid` is meaningful. Built only by the sanitizer script; never timed, never
 * part of `make`. Exit code 0 (the result is not checked: it may be wrong).
 */
#include "../src/barrier.h"
#include "../src/common.h"

#include <stdio.h>
#include <stdlib.h>

#define T     4
#define N     34 /* 32 inner rows: 8 per thread */
#define ITERS 200

static double g_u[2][N * N];
static int g_cur; /* INTENDED DATA RACE (no second barrier) */
static struct barrier g_bar;

static void *worker(void *arg)
{
    const long t = (long)(intptr_t)arg;
    const long lo = 1 + t * (N - 2) / T, hi = 1 + (t + 1) * (N - 2) / T;
    for (int k = 0; k < ITERS; k++) {
        const int cur = g_cur; /* races with thread 0's write below */
        const double *src = g_u[cur];
        double *dst = g_u[1 - cur];
        for (long i = lo; i < hi; i++)
            for (long j = 1; j < N - 1; j++)
                dst[i * N + j] = 0.25 * (src[(i - 1) * N + j] + src[(i + 1) * N + j] + src[i * N + j - 1] +
                                         src[i * N + j + 1]);
        (void)barrier_wait(&g_bar);
        if (t == 0)
            g_cur = 1 - cur;
        /* MISSING: barrier_wait #2 */
    }
    return NULL;
}

int main(void)
{
    for (int j = 0; j < N; j++)
        g_u[0][j] = g_u[1][j] = 1.0; /* top border */
    barrier_init(&g_bar, T);
    pthread_t tids[T];
    for (long t = 0; t < T; t++)
        CHECK_PT(pthread_create(&tids[t], NULL, worker, (void *)(intptr_t)t));
    for (int t = 0; t < T; t++)
        CHECK_PT(pthread_join(tids[t], NULL));
    barrier_destroy(&g_bar);
    printf("grid race control done (u[1][1] = %g)\n", g_u[g_cur][N + 1]);
    return 0;
}
