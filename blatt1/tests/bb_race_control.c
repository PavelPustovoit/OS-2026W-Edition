/*
 * bb_race_control.c – NEGATIVE CONTROL for tests/run_sanitizers.sh (not part of the submission programs).
 *
 * INTENDED DATA RACE: while one producer and one consumer use a bounded buffer correctly, main reads
 * bb.count (struct on main's stack, like in buffer.c) and bb.buf[0] (heap ring storage) WITHOUT the
 * mutex. TSan, Helgrind and DRD (--check-stack-var=yes) must report this. It shows that the tools
 * really observe the buffer's shared fields, so their silence on `buffer` is meaningful.
 * Built only by the sanitizer script; never timed, never part of `make`.
 */
#include "../src/bounded_buffer.h"
#include "../src/common.h"

#include <stdio.h>

#define ITEMS 2000

static struct bounded_buffer *g_bb;

static void *producer(void *arg)
{
    (void)arg;
    for (long i = 0; i < ITEMS; i++)
        if (bb_put(g_bb, i) != BB_OK)
            return (void *)1;
    return NULL;
}

static void *consumer(void *arg)
{
    (void)arg;
    bb_item x;
    long n = 0;
    while (bb_get(g_bb, &x) == BB_OK)
        n++;
    return n == ITEMS ? NULL : (void *)1;
}

int main(void)
{
    struct bounded_buffer bb; /* on main's stack, as in buffer.c */
    g_bb = &bb;
    bb_init(&bb, 2);

    pthread_t p, c;
    CHECK_PT(pthread_create(&c, NULL, consumer, NULL));
    CHECK_PT(pthread_create(&p, NULL, producer, NULL));

    volatile size_t sink = 0;
    for (int i = 0; i < 20000; i++) {
        sink += bb.count;          /* INTENDED DATA RACE: unlocked read of a mutex-protected field */
        sink += (size_t)bb.buf[0]; /* INTENDED DATA RACE: unlocked read of a ring slot */
    }

    void *rp, *rc;
    CHECK_PT(pthread_join(p, &rp));
    bb_close(&bb);
    CHECK_PT(pthread_join(c, &rc));
    bb_destroy(&bb);
    printf("race control done (sink=%zu)\n", (size_t)sink);
    return (rp == NULL && rc == NULL) ? 0 : 1;
}
