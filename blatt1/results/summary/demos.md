# Demonstrations (E1-race, E2 functional, E3)

## E1-race – intended data race (`counter --variant race`, N = 1e6 per thread)

Not a timing experiment. lost = expected − actual.

| T | runs | expected | lost min | lost median | lost max | lost/expected median | correct by chance |
|---|---|---|---|---|---|---|---|
| 2 | 10 | 2000000 | 835908 | 949850 | 991398 | 0.475 | 0/10 |
| 8 | 10 | 8000000 | 5487051 | 6044050 | 6527765 | 0.756 | 0/10 |

## E2 – bounded buffer functional matrix

36/36 configurations passed (exit 0, verdict OK). M = 10 000 items per producer.

| C | P | K | jitter µs | expected | consumed | missing | dup | FIFO viol. | early ends | put after close | wall s | rc | verdict |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 1 | 1 | 1 | 0us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.490793 | 0 | OK |
| 1 | 1 | 1 | 50us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.041246 | 0 | OK |
| 1 | 1 | 4 | 0us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.474289 | 0 | OK |
| 1 | 1 | 4 | 50us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.141739 | 0 | OK |
| 1 | 4 | 1 | 0us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.938253 | 0 | OK |
| 1 | 4 | 1 | 50us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 4.662074 | 0 | OK |
| 1 | 4 | 4 | 0us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.885177 | 0 | OK |
| 1 | 4 | 4 | 50us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.642106 | 0 | OK |
| 1 | 8 | 2 | 0us | 80000 | 80000 | 0 | 0 | 0 | 0 | BB_CLOSED | 3.923310 | 0 | OK |
| 1 | 8 | 2 | 50us | 80000 | 80000 | 0 | 0 | 0 | 0 | BB_CLOSED | 5.128529 | 0 | OK |
| 1 | 2 | 8 | 0us | 20000 | 20000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.967764 | 0 | OK |
| 1 | 2 | 8 | 50us | 20000 | 20000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.284134 | 0 | OK |
| 2 | 1 | 1 | 0us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.261421 | 0 | OK |
| 2 | 1 | 1 | 50us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.007287 | 0 | OK |
| 2 | 1 | 4 | 0us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.303482 | 0 | OK |
| 2 | 1 | 4 | 50us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.192088 | 0 | OK |
| 2 | 4 | 1 | 0us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.268325 | 0 | OK |
| 2 | 4 | 1 | 50us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 4.656802 | 0 | OK |
| 2 | 4 | 4 | 0us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.976529 | 0 | OK |
| 2 | 4 | 4 | 50us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.313307 | 0 | OK |
| 2 | 8 | 2 | 0us | 80000 | 80000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.989361 | 0 | OK |
| 2 | 8 | 2 | 50us | 80000 | 80000 | 0 | 0 | 0 | 0 | BB_CLOSED | 5.018756 | 0 | OK |
| 2 | 2 | 8 | 0us | 20000 | 20000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.487941 | 0 | OK |
| 2 | 2 | 8 | 50us | 20000 | 20000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.266350 | 0 | OK |
| 16 | 1 | 1 | 0us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.030700 | 0 | OK |
| 16 | 1 | 1 | 50us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.973113 | 0 | OK |
| 16 | 1 | 4 | 0us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.144347 | 0 | OK |
| 16 | 1 | 4 | 50us | 10000 | 10000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.161828 | 0 | OK |
| 16 | 4 | 1 | 0us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.558784 | 0 | OK |
| 16 | 4 | 1 | 50us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 4.706034 | 0 | OK |
| 16 | 4 | 4 | 0us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.243431 | 0 | OK |
| 16 | 4 | 4 | 50us | 40000 | 40000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.093864 | 0 | OK |
| 16 | 8 | 2 | 0us | 80000 | 80000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.554863 | 0 | OK |
| 16 | 8 | 2 | 50us | 80000 | 80000 | 0 | 0 | 0 | 0 | BB_CLOSED | 5.083461 | 0 | OK |
| 16 | 2 | 8 | 0us | 20000 | 20000 | 0 | 0 | 0 | 0 | BB_CLOSED | 0.152645 | 0 | OK |
| 16 | 2 | 8 | 50us | 20000 | 20000 | 0 | 0 | 0 | 0 | BB_CLOSED | 1.268666 | 0 | OK |

## E3a/E3c – bank invariants (A=16, B=1000, X=1e5, M=500, ordered, seed 1 in every run)

Identical proposal lists in every run; differences come only from the interleaving.

| run kind | T | runs | all OK | sum == A·B | min balance ≥ 0 | lowest ever min | ok+rejected == T·X | ok count min / median / max | distinct ok counts | snapshots (audit) | bad snapshots |
|---|---|---|---|---|---|---|---|---|---|---|---|
| E3a | 8 | 10 | 10/10 | 10/10 | 10/10 | 0 | 10/10 | 635538 / 637050 / 637601 | 10 | – | – |

## E3b – reproducibility of the proposals (`--dump-proposals 0`, X=1e5)

| run | lines | sha256 (first 16 hex) | rc |
|---|---|---|---|
| seed1-T8-a | 100000 | 470a70c169f00a07 | 0 |
| seed1-T8-b | 100000 | 470a70c169f00a07 | 0 |
| seed1-T2 | 100000 | 470a70c169f00a07 | 0 |
| seed2-T8 | 100000 | 62e6c1b58adeaf39 | 0 |

Same seed twice: identical; seed 1 with T=2 vs T=8: identical; seed 2: different.

## E3d/E3e – deadlock demo (`tests/deadlock_demo.sh`, A=2, T=2, X=1e6)

Command: `RUNS=10 TIMEOUT_S=5 BT_LOG=results/logs/E3d_deadlock_bt.txt bash tests/deadlock_demo.sh` (exit 0). Watchdog S = 5 s (detection only). The time to deadlock is **not measured** (A3 review F5): the process time printed by the script includes the watchdog and is therefore ≈ S; the deadlock itself happened at some point ≤ S after the start.

    run 1: DEADLOCK detected (process time 5.01s incl. 5s watchdog); 2 of 2 accounts locked
    run 2: DEADLOCK detected (process time 5.01s incl. 5s watchdog); 2 of 2 accounts locked
    run 3: DEADLOCK detected (process time 5.01s incl. 5s watchdog); 2 of 2 accounts locked
    run 4: DEADLOCK detected (process time 5.01s incl. 5s watchdog); 2 of 2 accounts locked
    run 5: DEADLOCK detected (process time 5.01s incl. 5s watchdog); 2 of 2 accounts locked
    run 6: DEADLOCK detected (process time 5.01s incl. 5s watchdog); 2 of 2 accounts locked
    run 7: DEADLOCK detected (process time 5.01s incl. 5s watchdog); 2 of 2 accounts locked
    run 8: DEADLOCK detected (process time 5.01s incl. 5s watchdog); 2 of 2 accounts locked
    run 9: DEADLOCK detected (process time 5.01s incl. 5s watchdog); 2 of 2 accounts locked
    run 10: DEADLOCK detected (process time 5.01s incl. 5s watchdog); 2 of 2 accounts locked
    INFO naive deadlock hit rate: 10/10 (completed: 0, other: 0)
    PASS naive lock order deadlocked and was detected (10/10)
    PASS every naive run ended (watchdog or completion), none hit the hard timeout
    PASS ordered control: 10/10 completed, all checks OK
    == summary: 3 passed, 0 failed ==

gdb `thread apply all bt` excerpt (full: `results/logs/E3d_deadlock_bt.txt`):

    Thread 1 "bank" received signal SIGUSR1, User defined signal 1.
    Thread 3 (Thread 0x7ffff73fe640 (LWP 2384194) "bank"):
    #1  __GI___lll_lock_wait (futex=futex@entry=0x55555555f050, private=0) at ./nptl/lowlevellock.c:49
    #2  0x00007ffff7c97f22 in lll_mutex_lock_optimized (mutex=0x55555555f050) at ./nptl/pthread_mutex_lock.c:48
    #3  ___pthread_mutex_lock (mutex=0x55555555f050) at ./nptl/pthread_mutex_lock.c:93
    #4  0x0000555555558988 in bank_transfer (b=0x7fffffffcb60, from=1, to=0, amount=237, order=LOCK_NAIVE) at src/accounts.c:50
    #5  0x00005555555568b2 in worker_main (arg=0x55555555f3d0) at src/bank.c:171
    Thread 2 (Thread 0x7ffff7bff640 (LWP 2384193) "bank"):
    #1  __GI___lll_lock_wait (futex=futex@entry=0x55555555f090, private=0) at ./nptl/lowlevellock.c:49
    #2  0x00007ffff7c97f22 in lll_mutex_lock_optimized (mutex=0x55555555f090) at ./nptl/pthread_mutex_lock.c:48
    #3  ___pthread_mutex_lock (mutex=0x55555555f090) at ./nptl/pthread_mutex_lock.c:93
    #4  0x0000555555558988 in bank_transfer (b=0x7fffffffcb60, from=0, to=1, amount=416, order=LOCK_NAIVE) at src/accounts.c:50
    #5  0x00005555555568b2 in worker_main (arg=0x55555555f3a0) at src/bank.c:171
    Thread 1 (Thread 0x7ffff7fae740 (LWP 2384187) "bank"):
    #1  __futex_abstimed_wait_common (cancel=true, private=0, abstime=0x0, clockid=0, expected=0, futex_word=0x7fffffffcc60) at ./nptl/futex-internal.c:87
    #2  __GI___futex_abstimed_wait_cancelable64 (futex_word=futex_word@entry=0x7fffffffcc60, expected=expected@entry=0, clockid=clockid@entry=0, abstime=abstime@entry=0x0, private=private@entry=0) at ./nptl/futex-internal.c:139
    #3  0x00007ffff7c93961 in __pthread_cond_wait_common (abstime=0x0, clockid=0, mutex=0x7fffffffcc10, cond=0x7fffffffcc38) at ./nptl/pthread_cond_wait.c:503

