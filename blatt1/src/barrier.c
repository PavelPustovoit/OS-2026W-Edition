/*
 * barrier.c – Aufgabe 4-A: reusable mutex + condition variable barrier with a generation counter.
 * Correctness argument: see barrier.h. No atomics, no busy waiting: all waiting is pthread_cond_wait
 * in a while loop.
 */
#include "barrier.h"

#include "common.h"

#include <errno.h>

void barrier_init(struct barrier *b, int n)
{
    if (n < 1)
        die_pt("barrier_init(n < 1)", EINVAL, __FILE__, __LINE__);
    CHECK_PT(pthread_mutex_init(&b->m, NULL));
    CHECK_PT(pthread_cond_init(&b->cv, NULL));
    b->n = n;
    b->count = 0;
    b->generation = 0;
}

int barrier_wait(struct barrier *b)
{
    int ret = 0;
    CHECK_PT(pthread_mutex_lock(&b->m));
    const unsigned long my_gen = b->generation; /* the round this thread arrives in */
    if (++b->count == b->n) {
        /* Last arriver: open the round. Reset count FIRST (still under m), so that a fast thread
         * re-entering for the next round counts in a fresh round. Then end this generation and
         * wake every waiter of it. */
        b->count = 0;
        b->generation++;
        CHECK_PT(pthread_cond_broadcast(&b->cv));
        ret = BARRIER_SERIAL_THREAD;
    } else {
        /* Wait until OUR round is over. `while`, not `if`: spurious wake-ups are possible. The
         * comparison with my_gen (not with count) separates our round from the next one. */
        while (b->generation == my_gen)
            CHECK_PT(pthread_cond_wait(&b->cv, &b->m));
    }
    CHECK_PT(pthread_mutex_unlock(&b->m));
    return ret;
}

void barrier_destroy(struct barrier *b)
{
    CHECK_PT(pthread_cond_destroy(&b->cv));
    CHECK_PT(pthread_mutex_destroy(&b->m));
}
