/*
 * accounts.c – Aufgabe 3. One mutex per account; the correctness and deadlock-freedom argument is in
 * accounts.h. No atomics, no busy waiting, no sleeping.
 */
#include "accounts.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

void bank_init(struct bank *b, int n, long initial)
{
    b->n = n;
    b->acc = xaligned_alloc(CACHE_LINE, (size_t)n, sizeof *b->acc);
    for (int i = 0; i < n; i++) { /* also touches every page before any timed region */
        b->acc[i].balance = initial;
        b->acc[i].lowest = initial;
        CHECK_PT(pthread_mutex_init(&b->acc[i].m, NULL));
    }
}

void bank_destroy(struct bank *b)
{
    /* pthread_mutex_destroy returns EBUSY for a mutex that is still locked, so a forgotten unlock
     * anywhere is caught here (CHECK_PT aborts with exit code 1). */
    for (int i = 0; i < b->n; i++)
        CHECK_PT(pthread_mutex_destroy(&b->acc[i].m));
    free(b->acc);
    b->acc = NULL;
}

bool bank_transfer(struct bank *b, int from, int to, long amount, enum lock_order order)
{
    if (from == to || from < 0 || to < 0 || from >= b->n || to >= b->n || amount <= 0) {
        /* Precondition violated (a bug in the caller). from == to would lock one mutex twice. */
        fprintf(stderr, "bank_transfer: invalid arguments from=%d to=%d amount=%ld\n", from, to, amount);
        _exit(EXIT_CHECK_FAILED);
    }
    struct account *src = &b->acc[from];
    struct account *dst = &b->acc[to];

    /* The ONLY difference between the two strategies is which lock is taken first. */
    struct account *first = src, *second = dst;           /* naive: from, then to */
    if (order == LOCK_ORDERED && to < from) {
        first = dst;                                       /* ordered: lower index first */
        second = src;
    }

    CHECK_PT(pthread_mutex_lock(&first->m));
    CHECK_PT(pthread_mutex_lock(&second->m));
    /* Both accounts locked: check + debit + credit form one atomic step (accounts.h, I1/I2). */
    bool ok = src->balance >= amount;
    if (ok) {
        src->balance -= amount;
        dst->balance += amount;
        if (src->balance < src->lowest) /* run-time check of I2 (only a debit can lower a balance) */
            src->lowest = src->balance;
    }
    /* Unlock in reverse order (any order would be correct; releasing never blocks). Both paths
     * (done and rejected) go through here, so no lock is ever left held. */
    CHECK_PT(pthread_mutex_unlock(&second->m));
    CHECK_PT(pthread_mutex_unlock(&first->m));
    return ok;
}

void bank_snapshot(struct bank *b, long *sum, long *min_balance, long *lowest_ever)
{
    /* Same global order as the transfers (increasing index): deadlock-free together with them. */
    for (int i = 0; i < b->n; i++)
        CHECK_PT(pthread_mutex_lock(&b->acc[i].m));
    /* All locks held: no transfer is in its critical section, the balances form one consistent state. */
    long s = 0, mn = b->acc[0].balance, low = b->acc[0].lowest;
    for (int i = 0; i < b->n; i++) {
        s += b->acc[i].balance;
        if (b->acc[i].balance < mn)
            mn = b->acc[i].balance;
        if (b->acc[i].lowest < low)
            low = b->acc[i].lowest;
    }
    for (int i = b->n - 1; i >= 0; i--)
        CHECK_PT(pthread_mutex_unlock(&b->acc[i].m));
    *sum = s;
    *min_balance = mn;
    *lowest_ever = low;
}
