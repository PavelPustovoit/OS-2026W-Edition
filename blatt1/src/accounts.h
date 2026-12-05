/*
 * accounts.h – Aufgabe 3: A bank accounts with integer balances, ONE MUTEX PER ACCOUNT.
 *
 * Shared data:
 *   acc[i].balance – protected by acc[i].m. Every read or write of a balance holds that account's
 *                    mutex (except bank_init / bank_destroy, which run single-threaded).
 *   acc[i].lowest  – minimum of acc[i].balance over time (updated after each debit), also under
 *                    acc[i].m. A negative balance that a later credit repairs would be invisible in
 *                    the final state; `lowest` makes I2 checkable at every instant.
 *   n              – number of accounts, constant after init (read-only).
 *
 * Invariants (hold whenever no transfer is inside its critical section):
 *   I1  sum of all balances == n * initial    (money is neither created nor destroyed)
 *   I2  every balance >= 0                     (no account is ever overdrawn)
 *
 * bank_transfer(from, to, amount): lock BOTH accounts, then
 *       if (from.balance >= amount) { from -= amount; to += amount; return true }  else return false
 *   then unlock both. Check, debit and credit happen while BOTH locks are held, so for every other
 *   thread the transfer is atomic: nobody can see (or change) the state between the check and the
 *   debit (no negative balance: I2) or between the debit and the credit (sum preserved: I1).
 *
 * Why it is correct (any interleaving):
 *   - Mutual exclusion per account: two transfers that share an account are serialized by that
 *     account's mutex; transfers on disjoint accounts run in parallel and cannot interfere.
 *   - I2: the check `from.balance >= amount` and the debit happen under from's lock without a gap,
 *     so the balance the check saw is still the balance that is debited.
 *   - I1: debit and credit happen in the same critical section (both locks held), and amounts are
 *     equal, so the sum after the section equals the sum before.
 *
 * Deadlock freedom (LOCK_ORDERED): there is one global lock order, the account index. Every thread
 * locks the LOWER index first, then the higher one (the auditor locks 0, 1, ..., n-1). Of the four
 * Coffman conditions (mutual exclusion, hold-and-wait, no preemption, circular wait) we break
 * CIRCULAR WAIT: a thread that holds lock i waits only for a lock j > i. A cycle in the wait-for
 * graph t1 -> t2 -> ... -> t1 would need the index of the awaited lock to grow along every edge and
 * still return to its start, which is impossible. So no deadlock, for any number of threads.
 *
 * LOCK_NAIVE (deadlock demo only): lock `from` first, then `to`. Thread 1 transfers 0 -> 1 (holds 0,
 * waits for 1) while thread 2 transfers 1 -> 0 (holds 1, waits for 0): circular wait, both block
 * forever. All four Coffman conditions hold.
 *
 * Consistent global snapshot (bank_snapshot): lock ALL accounts in index order (same global order,
 * so the auditor cannot take part in a deadlock in ordered mode), read all balances, unlock. While
 * all locks are held no transfer can be inside its critical section (it would hold two of them), so
 * no transfer is "half done": the snapshot is the state at one instant and I1/I2 must hold exactly.
 * (Two-phase locking: all locks are acquired before any is released.)
 *
 * Memory ordering: pthread_mutex_lock/unlock order every balance access. The unlock of a transfer
 * happens-before the next lock of the same mutex, so the next owner sees the new balance.
 *
 * False sharing: each account (balance + mutex) is aligned to its own 64-byte cache line, so
 * transfers on different accounts do not invalidate each other's cache lines.
 *
 * No atomics, no busy waiting: a blocked thread waits inside pthread_mutex_lock.
 */
#ifndef ACCOUNTS_H
#define ACCOUNTS_H

#include "common.h"

#include <pthread.h>
#include <stdbool.h>

struct account {
    _Alignas(CACHE_LINE) long balance; /* protected by m */
    long lowest;                       /* lowest balance this account ever had (checks I2 at ALL times,
                                          not only at the end); protected by m */
    pthread_mutex_t m;
};
_Static_assert(sizeof(struct account) == CACHE_LINE, "one account per cache line");

enum lock_order {
    LOCK_ORDERED, /* lower index first: deadlock-free (the default) */
    LOCK_NAIVE,   /* `from` first, then `to`: CAN DEADLOCK, demo only */
};

struct bank {
    struct account *acc; /* n accounts, cache-line aligned */
    int n;               /* >= 2, constant after init */
};

void bank_init(struct bank *b, int n, long initial); /* single-threaded */
void bank_destroy(struct bank *b);                   /* single-threaded, no lock may be held */

/* Atomically move `amount` (> 0) from account `from` to account `to` (from != to) if
 * from.balance >= amount. Returns true if the transfer was done, false if it was rejected
 * (insufficient funds; nothing changed). */
bool bank_transfer(struct bank *b, int from, int to, long amount, enum lock_order order);

/* Consistent snapshot: locks all accounts in index order, returns the sum, the minimum current balance
 * and the minimum of `lowest` (lowest balance any account ever had). */
void bank_snapshot(struct bank *b, long *sum, long *min_balance, long *lowest_ever);

#endif /* ACCOUNTS_H */
