/*
 * bounded_buffer.c – Aufgabe 2. One mutex + two condition variables; the correctness argument
 * (shared data, invariants I1–I4, wake-up rules) is in bounded_buffer.h.
 * No atomics, no busy waiting, no sleeping: every wait is pthread_cond_wait in a while loop.
 */
#include "bounded_buffer.h"

#include "common.h"

#include <stdlib.h>

void bb_init(struct bounded_buffer *b, size_t capacity)
{
    CHECK_PT(pthread_mutex_init(&b->m, NULL));
    CHECK_PT(pthread_cond_init(&b->not_full, NULL));
    CHECK_PT(pthread_cond_init(&b->not_empty, NULL));
    b->buf = xmalloc(capacity * sizeof *b->buf);
    b->capacity = capacity;
    b->head = 0;
    b->tail = 0;
    b->count = 0;
    b->closed = false;
    b->waits_not_full = 0;
    b->waits_not_empty = 0;
}

void bb_destroy(struct bounded_buffer *b)
{
    free(b->buf);
    b->buf = NULL;
    CHECK_PT(pthread_cond_destroy(&b->not_empty));
    CHECK_PT(pthread_cond_destroy(&b->not_full));
    CHECK_PT(pthread_mutex_destroy(&b->m));
}

enum bb_status bb_put(struct bounded_buffer *b, bb_item item)
{
    CHECK_PT(pthread_mutex_lock(&b->m));
    /* while, not if: spurious wake-ups, and another producer may fill the freed slot first. */
    while (b->count == b->capacity && !b->closed) {
        b->waits_not_full++;
        CHECK_PT(pthread_cond_wait(&b->not_full, &b->m));
    }
    if (b->closed) {
        /* Defined behaviour after close: reject, store nothing (keeps I4). Caller keeps the item. */
        CHECK_PT(pthread_mutex_unlock(&b->m));
        return BB_CLOSED;
    }
    /* Here count < capacity (loop exit with !closed), so slot `tail` is free. */
    b->buf[b->tail] = item;
    b->tail = (b->tail + 1) % b->capacity;
    b->count++;                                    /* I1, I2 restored */
    CHECK_PT(pthread_cond_signal(&b->not_empty));  /* one new item -> one consumer may proceed */
    CHECK_PT(pthread_mutex_unlock(&b->m));
    return BB_OK;
}

enum bb_status bb_get(struct bounded_buffer *b, bb_item *out)
{
    CHECK_PT(pthread_mutex_lock(&b->m));
    /* while, not if: spurious wake-ups, and another consumer may take the item first (stolen wake-up). */
    while (b->count == 0 && !b->closed) {
        b->waits_not_empty++;
        CHECK_PT(pthread_cond_wait(&b->not_empty, &b->m));
    }
    if (b->count == 0) {
        /* Loop exit with count == 0 means closed && empty: by I4 nothing can arrive any more. */
        CHECK_PT(pthread_mutex_unlock(&b->m));
        return BB_CLOSED;
    }
    /* count > 0: hand out the oldest item (also after close: remaining items are drained). */
    *out = b->buf[b->head];
    b->head = (b->head + 1) % b->capacity;
    b->count--;                                    /* I1, I2 restored */
    CHECK_PT(pthread_cond_signal(&b->not_full));   /* one free slot -> one producer may proceed */
    CHECK_PT(pthread_mutex_unlock(&b->m));
    return BB_OK;
}

void bb_close(struct bounded_buffer *b)
{
    CHECK_PT(pthread_mutex_lock(&b->m));
    b->closed = true; /* I3: only ever set, never cleared */
    /* broadcast, not signal: the predicate changed for EVERY waiter (all consumers on an empty buffer
     * must return BB_CLOSED; producers still waiting on a full buffer must return BB_CLOSED). */
    CHECK_PT(pthread_cond_broadcast(&b->not_empty));
    CHECK_PT(pthread_cond_broadcast(&b->not_full));
    CHECK_PT(pthread_mutex_unlock(&b->m));
}

bool bb_is_closed(struct bounded_buffer *b)
{
    CHECK_PT(pthread_mutex_lock(&b->m));
    bool closed = b->closed;
    CHECK_PT(pthread_mutex_unlock(&b->m));
    return closed;
}

void bb_wait_stats(struct bounded_buffer *b, unsigned long *waits_not_full, unsigned long *waits_not_empty)
{
    CHECK_PT(pthread_mutex_lock(&b->m));
    *waits_not_full = b->waits_not_full;
    *waits_not_empty = b->waits_not_empty;
    CHECK_PT(pthread_mutex_unlock(&b->m));
}
