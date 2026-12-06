# Review A4 – 2026-12-06 – Verdict: PASS

Reviewed commit: 2689815 (blatt-PavelPustovoit). Reviewer: os-checker, round 1.

## Summary (3 lines)
The mutex+cond barrier (`src/barrier.c`) is the textbook generation-counter design and is correct for any interleaving, including n=1, spurious wake-ups and fast re-entry; the grid uses it correctly (compute -> #1 -> thread-0 swap -> #2) and both barriers are shown to be necessary.
Clean build (0 warnings), `make test` 202/202, `run_sanitizers.sh all` 90/90, my own TSan x3 runs, helgrind/DRD/memcheck, 100-iteration loops, oversubscription (T=32 on 8 CPUs) and `taskset -c 0` all passed.
There are no BLOCKER or MAJOR findings. F1 is MINOR (`--spurious-us 0` makes the test-only injector poll) and F2–F4 are NITs.

## Findings
| ID | Severity | file:line | Problem | Suggested fix |
|----|----------|-----------|---------|---------------|
| F1 | MINOR | src/barrier_test.c:174-176, :352 (range 0..1e6); tests/run_tests.sh (`"2 0" "4 0" "$P 0"`), tests/run_sanitizers.sh (`--spurious-us 0`) | With `--spurious-us 0`, `deadline_after_us(0)` lies in the past, so `pthread_cond_timedwait` returns ETIMEDOUT at once. The injector then loops lock/broadcast/unlock/check `done` without blocking. That polls `done` outside A5. The injector is test-only, untimed and has no effect on correctness, but a strict grader could read it as busy waiting outside A5. It also takes a CPU away from the workers during those tests. | Make the lower bound 1 µs (`parse_long(optarg, 1, ...)`) and use e.g. `--spurious-us 1` in the tests. Check that the if-mutant is still caught (with U=0 it was caught on the first run). Alternatively, explain in one sentence in the report that U=0 is a deliberate stress mode. |
| F2 | NIT | src/grid.c:304 | The comment says `!(d <= md)` "also propagates NaN". It does not: once `md` is NaN, the next finite `d` gives `!(d <= NaN)` = true and overwrites `md`. No impact, because NaN in inner cells is caught by `bad_range` (grid.c:290) and on the border by `bad_border`. | `if (isnan(d)) { md = d; break; } if (d > md) md = d;`, or fix the comment. |
| F3 | NIT | src/barrier_test.c:21-26 | Under `--spurious-us` the injector's extra broadcasts also rescue a `signal`-instead-of-`broadcast` mutant (my run: `signal` mutant spur=0 exit, plain=124 timeout). This is fine because the plain runs catch it. The report should still say that spur runs test predicate re-checking, not wake-up completeness. | Add a sentence to the report / PLAN deviations. |
| F4 | NIT | PLAN §6 A4-A vs. barrier_test.c:9-13 | PLAN §6 describes the `>=` / `<=` check pair, while the code uses the exact `==` check. This is documented in PLAN Deviations M4 and is stronger, so nothing needs fixing. Only make sure the report describes the `==` version. | none (report wording) |

Sheet compliance (checklist §1):
- `grep -nE 'pthread_barrier|pthread_spin|pthread_rwlock|sem_(init|wait|post)|#pragma omp|<thread>|atomic_wait|futex|stdatomic|atomic_|sched_yield' src/barrier* src/grid.c` found nothing. The only `nanosleep` is `simulate_work_ns` (common.c:132), used by `--jitter-us` (work simulation).
- The only waits are `pthread_cond_wait` inside `while` (barrier.c:111-112), the start gate (common, already reviewed in A1), and the injector's `pthread_cond_timedwait`, which only paces it (see F1).
- Every pthread call is wrapped in `CHECK_PT`, and allocation uses `xmalloc`/`xcalloc`. Every thread is joined, including the injector (barrier_test.c:238). Mutexes and condition variables are destroyed (barrier_test.c:256-262, grid.c:271-272), and memcheck shows 0 bytes in use at exit.
- PLAN §4 CLI is present for both programs. `barrier_test`: `--barrier`, `--rounds`, `--jitter-us`, `--threads`, `--seed`, `--reps`, `--csv`, `--help`. `grid`: `--barrier none|cond`, `--size`, `--iters`, `--imbalance`, `--work`, `--tol`, `--no-verify`. `--barrier spin` currently exits 2, as stated.

## Correctness argument

### A4-A barrier (src/barrier.c)
**Shared data:**
- `count` and `generation`: protected by `b->m` (every access is between lock and unlock, barrier.c:98-114).
- `n`: constant after init.

**Invariant while m is free:**
- `0 <= count < n`.
- The `count` blocked threads are exactly the arrivers of round `generation`, and each of them holds `my_gen == generation`.

**Why it holds:**
- **Nobody leaves early.** A thread leaves only in one of two ways:
  - It is the n-th arriver of its round.
  - Or it sees `generation != my_gen`. Only the n-th arriver of round `my_gen` changes `generation`, and that needs all n threads to have arrived.
- **No lost wake-up.** The last arriver changes `generation` and broadcasts while it holds m. A waiter either:
  - is already blocked in `pthread_cond_wait` (it released m atomically with blocking) and receives the broadcast, or
  - has not yet re-checked the predicate and finds it already true when it reacquires m.
- **Broadcast, not signal.** All n-1 waiters must wake up.
- **Spurious wake-ups** cause another iteration of the `while` loop.
- **Wrap-around.** `generation` is an `unsigned long` and is only compared with `==`. A waiter of round g could only be fooled after 2^64 further rounds, and no further round can complete without that waiter. So wrap-around is impossible in practice and harmless in principle.
- **n = 1.** `++count == 1 == n` on every call, so the thread never waits and gets SERIAL every time. Tested: `--threads 1 --rounds 1000` gives serial=2000 OK, `grid --threads 1` gives max_abs_diff=0, and run_tests uses n=1 with 1e5 rounds.

**Round-separation trace** (n=3, threads A, B, C, round g):
1. A: lock, `my_gen=g`, `count=1`, `wait` (releases m).
2. B: lock, `my_gen=g`, `count=2`, `wait`.
3. C: lock, `count=3==n` -> `count=0`, `generation=g+1`, broadcast, unlock, return SERIAL. A and B are now runnable but have not run yet.
4. C (fast) re-enters immediately: lock, `my_gen=g+1`, `count=1`, `wait` (releases m).
5. A reacquires m: `generation (g+1) != my_gen (g)` -> leaves round g. B does the same.
6. A and B enter round g+1: `count` becomes 2, then 3 -> B is last, `count=0`, `generation=g+2`, broadcast. C wakes and sees `g+2 != g+1` -> leaves.

C's re-entry could not have completed round g+1 alone. That would need `count` to reach n in round g+1, which requires A and B to arrive there, i.e. to have left round g first. Because `count` was reset before the unlock in step 3, C's arrival counts in the fresh round.

**Counter-check with mutants** (my own, built in the scratchpad; src untouched):

| Mutant | barrier_test plain | barrier_test --spurious-us 0 | grid |
|--------|--------------------|------------------------------|------|
| `if` instead of `while` | 0 (not caught) | **1** (caught) | 0 (not caught) |
| no `count = 0` reset | **124** (deadlock) | **124** | **124** |
| `signal` instead of `broadcast` | **124** | 0 (see F3) | **124** |
| predicate `while (count != 0)` (no generation) | **124** | **124** | **124** |

Every mutant is caught by at least one test in `make test`. The `if` mutant is caught only through the injector, as the coder claimed.

**Memory ordering.** All writes before `barrier_wait` happen-before the writer's unlock of m. The last arriver locks m after all those unlocks, and every waiter relocks m after the last arriver's unlock. So everything written before the barrier is visible after the barrier, in every thread. This is the argument in barrier.h:44-49, and it is correct.

### Injector (`--spurious-us`), test-only (barrier_test.c:159-184)
- It locks `b.m`, broadcasts `b.cv` and unlocks. It never touches `count` or `generation`. POSIX allows broadcasting at any time, and for a correct barrier this is indistinguishable from a spurious wake-up. So it cannot break a correct barrier. It can only expose a missing `while`.
- Stop: main sets `done` under `test_m` after all workers have been joined, then broadcasts `done_cv` and joins the injector (barrier_test.c:233-239). Only after that is `barrier_destroy` called (barrier_test.c:259-262), so the condition variable is never destroyed while it is in use.
- It is outside the timed region (stop and join come after `w1`). It is test-only, documented in `--help`, and rejected for non-cond barriers (barrier_test.c:388).

### barrier_test check (exactness)
- `arrived` is incremented before wait #1 of round r. Nobody can leave #1 before all T threads have incremented, so `arrived >= (r+1)T`.
- Increments for round r+1 happen only after a thread has left #2 of round r, and that requires every thread to have finished its check. So `arrived <= (r+1)T` during every check, and `==` is exact.
- The SERIAL count is checked against the number of barrier rounds.

### A4-B grid (src/grid.c)
**Shared data:**
- `u[0]`, `u[1]`: the two grids.
- `cur`: an int with no lock, written only by thread 0 (grid.c:212-213).

**Compute phase.** Thread t writes only rows lo..hi-1 of `dst`, and only the inner columns. It reads rows lo-1..hi of `src`. Nobody writes `src` in this phase, so there is no conflict. The `restrict` qualifiers are valid because src and dst are different buffers.

**Swap between the barriers.** `s->cur = 1 - cur` is executed by t==0 strictly after wait #1 and before wait #2 (grid.c:211-214).

**Barrier #1 is needed** so that:
- every row of `dst` is complete before anyone reads it as `src` in the next iteration (halo rows come from the neighbours);
- the write to `cur` does not race with other threads' reads of `cur` at the start of the current iteration (those reads happen before #1).

Removing #1 failed 20/20 runs (wrong result).

**Barrier #2 is needed** so that:
- thread 0's write to `cur` happens-before every read of `cur` in the next iteration (otherwise there is a data race, and a fast thread may use the stale `cur`);
- a fast thread does not start writing into the buffer that slow threads still read.

Removing #2 failed 20/20 runs. It is also the negative control `tests/grid_race_control.c`, which TSan, Helgrind and DRD each report.

**Could one barrier suffice?** Only if each thread computed `cur` locally (k parity) instead of reading a shared `cur`. With the sheet's design (thread 0 swaps a shared index), both barriers are required.

**Idle threads.** With T > N-2, `lo == hi`, so the compute loop is empty. Both barriers are still called, because the loop body has no early `continue` (grid.c:203-215). Tested: N=18 with T=23 (7 idle) and T=20; N=3 with T=4.

**Borders.**
- `grid_init` writes identical borders into both buffers (grid.c:236-237). `compute_rows` writes only i in 1..N-2 and j in 1..N-2, so the borders are never written.
- The verification checks the border of both buffers (grid.c:288), the inner range [0,1], and `max|u - ref| <= tol` against a separate sequential reference (grid.c:296-309). The tests show max_abs_diff=0 and an identical checksum.

**`--imbalance` and `--work`.** Recomputing the block is idempotent (same src, same dst). The `asm` memory clobber and the `+r` asm keep -O2 from folding the work. The ratio tests in `make test` passed (>= 3x).

**Timing.** The timed region runs from `gate_open` to the last `pthread_join` (grid.c:259-267, barrier_test.c:223-231):
- Allocation, initialization (pre-touch) and thread creation come before it.
- Verification and the reference run come after it, and nothing is printed inside it.
- Thread exit and join are inside, which is consistent with A1–A3.

**CSV.**
- grid prints `grid,<barrier>,T,N,K,imb=F;work=W,rep,wall_s,cpu_s,ok`, which matches PLAN §5. For `none`, T=1.
- barrier_test prints `barrier_test,<barrier>,T,R,J,verify=V;spur=U|off,rep,...`, which matches the updated §5.
- The column tests in `make test` pass.

### Helgrind suppression `glibc-cond-wait-internal-signal` (tests/helgrind.supp)
- Without the suppression, `barrier_test --threads 3 --rounds 100 --spurious-us 0` produced 2–3 reports in each of 3 runs. In every report the frame directly above the Helgrind interceptor is `__pthread_cond_wait_common (pthread_cond_wait.c:599)` / `pthread_cond_wait@@GLIBC_2.3.2`, called from `barrier_wait (barrier.c:40)`. This is glibc's internal re-signal for a possibly stolen wake-up, not program code.
- With the suppression, 3 out of 3 runs show `ERROR SUMMARY: 0 errors`.
- **Narrowness probe**: a scratch program that calls `pthread_cond_signal` from `main` without holding the mutex was **still reported** with the suppression file ("associated lock is not held by any thread", 1 error).
- The entry has no `...` wildcard between the interceptor frame and `__pthread_cond_wait_common`, so program-side calls do not match it, and Race/LockOrder kinds are unaffected. The negative controls are still reported by Helgrind (suite).

## Tool results
| Command | Result |
|---------|--------|
| `make clean && make` | 0 `warning:` lines (-Werror) |
| `make debug tsan` | builds |
| `make test` | `== summary: 202 passed, 0 failed ==`, rc 0 |
| `tests/run_sanitizers.sh all` | `== summary: 90 passed, 0 failed ==`, rc 0. Includes the TSan A4 configs (3x each), memcheck, helgrind and drd (`--check-stack-var=yes`), and the grid_race_control negative control reported by TSan (exit 66), Helgrind and DRD |
| My TSan runs, 3 rounds each (`setarch -R`, `halt_on_error=1 second_deadlock_stack=1`): `barrier_test -t3 -R500 -j5`, `barrier_test -t6 -R300 --spurious-us 5`, `grid -t5 -N20 -K100 -F2`, `grid -t25 -N10 -K30` | 12/12 rc 0, 0 warnings |
| `valgrind --leak-check=full ./build/debug/grid --threads 5 --size 12 --iters 10 --reps 2` | 0 errors, 0 bytes in use at exit |
| `valgrind --tool=drd --check-stack-var=yes ./build/debug/grid --threads 4 --size 14 --iters 10` | 0 errors |
| helgrind barrier_test spurious, without supp / with supp | 2–3 glibc-internal Misc reports / 0 errors (3 runs each) |
| helgrind supp probe (program-side unlocked signal) | still reported -> the suppression is narrow |
| `barrier_test --barrier spin` | exit 2 (usage error, as intended until M5) |

## Tests run
- 100 iterations of `barrier_test --threads 4 --rounds 200 --jitter-us 3 --seed i` and `grid --threads 7 --size 20 --iters 40`: 0/200 failures.
- Oversubscription (8 CPUs), 20 iterations of `barrier_test --threads 32 --rounds 200` and `grid --threads 32 --size 40 --iters 30`: 0/40 failures.
- `taskset -c 0`, 20 iterations of `barrier_test --threads 4 --rounds 300 --spurious-us 0` and `grid --threads 9 --size 20 --iters 50`: 0/40 failures.
- Barrier mutants (4) x 3 configurations, and grid mutants (no #1, no #2) x 20 runs: see the tables above.
- n=1: `barrier_test --threads 1 --rounds 1000` gives serial=2000 errors=0 OK; `grid --threads 1` gives max_abs_diff=0 OK.
- Stress loops were kept small (50–100 iterations) because a barrier crossing on this WSL2 machine costs 50 µs–1 ms (time budget).
