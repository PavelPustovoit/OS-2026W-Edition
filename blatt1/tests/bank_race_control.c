/*
 * bank_race_control.c – NEGATIVE CONTROL for tests/run_sanitizers.sh (not part of the submission programs).
 *
 * INTENDED DATA RACE: two threads run correct transfers with bank_transfer (accounts.c), while main
 * reads acc[0].balance and acc[1].balance WITHOUT the account mutexes (an "audit" that skips the locks).
 * TSan, Helgrind and DRD must report this. It shows that the tools really observe the balances, so
 * their silence on `bank` is meaningful. Built only by the sanitizer script; never timed, never part
 * of `make`.
 */
#include "../src/accounts.h"
#include "../src/common.h"

#include <stdio.h>

#define TRANSFERS 2000

static struct bank g_bank;

static void *mover(void *arg)
{
    int dir = *(int *)arg; /* thread 0: 0 -> 1, thread 1: 1 -> 0 (ordered locking: no deadlock) */
    for (int i = 0; i < TRANSFERS; i++)
        (void)bank_transfer(&g_bank, dir, 1 - dir, 1, LOCK_ORDERED);
    return NULL;
}

int main(void)
{
    bank_init(&g_bank, 2, 100);
    int dirs[2] = { 0, 1 };
    pthread_t t[2];
    for (int i = 0; i < 2; i++)
        CHECK_PT(pthread_create(&t[i], NULL, mover, &dirs[i]));

    volatile long sink = 0;
    for (int i = 0; i < 20000; i++)
        sink += g_bank.acc[0].balance + g_bank.acc[1].balance; /* INTENDED DATA RACE: no locks held */

    for (int i = 0; i < 2; i++)
        CHECK_PT(pthread_join(t[i], NULL));
    long sum, min_balance, lowest_ever;
    bank_snapshot(&g_bank, &sum, &min_balance, &lowest_ever);
    bank_destroy(&g_bank);
    printf("race control done (sink=%ld, sum=%ld)\n", (long)sink, sum);
    return sum == 200 && min_balance >= 0 && lowest_ever >= 0 ? 0 : 1;
}
