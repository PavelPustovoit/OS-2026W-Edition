/*
 * bounded_buffer.h – Aufgabe 2: FIFO ring buffer of fixed capacity C for P producers and K consumers.
 *
 * Synchronization: ONE mutex `m` and two condition variables. No atomics, no busy waiting.
 *   not_full  – producers wait here while the buffer is full   (predicate: count < capacity || closed)
 *   not_empty – consumers wait here while the buffer is empty  (predicate: count > 0 || closed)
 *   Only producers wait on not_full and only consumers wait on not_empty, so a signal on one of
 *   them always reaches a thread of the right kind.
 *
 * Shared data (all fields; every access holds m, except init/destroy, which run single-threaded):
 *   buf[0..capacity-1], head (index of the oldest item), tail (index of the next free slot),
 *   count (number of stored items), closed (true after bb_close), waits_* (statistics only).
 *
 * Invariant (holds whenever m is free):
 *   I1  0 <= count <= capacity
 *   I2  the stored items are buf[head], buf[(head+1) % C], ..., buf[(head+count-1) % C], oldest first,
 *       and tail == (head + count) % C                                       -> FIFO order
 *   I3  closed only changes from false to true (bb_close), never back
 *   I4  after closed == true no item is ever added (bb_put checks closed under m before enqueueing)
 *
 * Operations and defined behaviour:
 *   bb_put(b, x)   blocks while full and not closed. Returns BB_OK after enqueueing x, or BB_CLOSED if
 *                  the buffer is (or becomes, while waiting) closed: x is then NOT stored and the caller
 *                  keeps ownership. This is the defined behaviour of put after close.
 *   bb_get(b, &x)  blocks while empty and not closed. Returns BB_OK with the oldest item, or BB_CLOSED
 *                  only when the buffer is closed AND empty. Items still stored at close time are
 *                  therefore drained first (each one is handed out exactly once), then every consumer
 *                  gets BB_CLOSED.
 *   bb_close(b)    marks the buffer closed and broadcasts BOTH condition variables, so that every
 *                  waiting consumer (and any producer still waiting) wakes up and sees the termination
 *                  condition. Idempotent.
 *
 * Why it is correct (any interleaving):
 *   - Mutual exclusion: every read/write of the shared fields holds m, so I1–I4 are only broken inside
 *     a critical section and restored before unlock (or before pthread_cond_wait releases m).
 *   - Each predicate is evaluated under m in a `while` loop. After a wake-up the thread re-acquires m
 *     and re-checks, so (a) spurious wake-ups and (b) "stolen" wake-ups (another consumer took the
 *     item between the signal and our re-acquisition of m) only lead to another wait, never to a get
 *     from an empty or a put into a full buffer.
 *   - Exactly once: an item is removed only by a dequeue under m (head advances, count decreases), so
 *     no two consumers can obtain the same slot, and an item is never overwritten before it was
 *     dequeued (put waits while count == capacity).
 *   - No lost wake-up: a thread waits only after seeing its predicate false under m, and
 *     pthread_cond_wait releases m atomically with blocking. Every state change that can make a
 *     predicate true (enqueue, dequeue, close) happens under m and is followed by signal/broadcast
 *     before m is released. One enqueue makes one item available -> signal(not_empty) releases one
 *     waiting consumer; that consumer either takes an item or finds count == 0 because someone else
 *     took it (then nothing is stranded). Same for dequeue/not_full. close changes the predicate for
 *     ALL waiters at once, hence broadcast (a single signal would leave the other waiters blocked
 *     forever).
 *   - Termination: once closed and empty, bb_get returns BB_CLOSED without waiting (I4: count can
 *     never grow again), so all consumers end after the remaining items are drained.
 *
 * Memory ordering: pthread_mutex_lock/unlock order all accesses: an item written by the producer
 * inside its critical section happens-before the consumer's critical section that dequeues it.
 */
#ifndef BOUNDED_BUFFER_H
#define BOUNDED_BUFFER_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

typedef long bb_item; /* items are integer ids in this exercise */

enum bb_status {
    BB_OK = 0,     /* item stored / item returned */
    BB_CLOSED = 1, /* put: buffer closed, item rejected; get: buffer closed and empty */
};

struct bounded_buffer {
    pthread_mutex_t m;          /* protects every field below */
    pthread_cond_t not_full;    /* producers wait: count == capacity && !closed */
    pthread_cond_t not_empty;   /* consumers wait: count == 0 && !closed */
    bb_item *buf;               /* ring storage, capacity slots */
    size_t capacity;            /* C >= 1, constant after init */
    size_t head;                /* index of the oldest item */
    size_t tail;                /* index of the next free slot */
    size_t count;               /* number of stored items */
    bool closed;                /* false -> true once */
    unsigned long waits_not_full;  /* statistics: pthread_cond_wait calls in bb_put */
    unsigned long waits_not_empty; /* statistics: pthread_cond_wait calls in bb_get */
};

void bb_init(struct bounded_buffer *b, size_t capacity); /* capacity >= 1 */
void bb_destroy(struct bounded_buffer *b);               /* no thread may use b any more */
enum bb_status bb_put(struct bounded_buffer *b, bb_item item);
enum bb_status bb_get(struct bounded_buffer *b, bb_item *out);
void bb_close(struct bounded_buffer *b);

/* True once bb_close was called (read under m). Used by tests: a consumer that got BB_CLOSED must
 * see true here, otherwise it ended early although the buffer was still open. */
bool bb_is_closed(struct bounded_buffer *b);

/* Statistics snapshot (taken under m). */
void bb_wait_stats(struct bounded_buffer *b, unsigned long *waits_not_full, unsigned long *waits_not_empty);

#endif /* BOUNDED_BUFFER_H */
