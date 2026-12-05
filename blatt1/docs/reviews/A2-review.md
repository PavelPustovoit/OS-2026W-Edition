# Review A2 – 2026-12-05 – Verdict: PASS

Round 1. Reviewed commit `4f26ae8` on branch `blatt-PavelPustovoit`: `src/bounded_buffer.{h,c}`, `src/buffer.c`,
`src/common.{h,c}` (xrealloc), `src/counter.c` (fflush), `tests/run_tests.sh`, `tests/run_sanitizers.sh`,
`tests/bb_race_control.c`, `docs/PLAN.md` (Deviations M2).

## Summary (3 lines)
The buffer is a textbook monitor: one mutex, two homogeneous condition variables, every wait in a `while` loop, signal under the lock per state change, and broadcast of both conditions on close. I checked the no-lost-wake-up argument formally (invariant below), and it holds for any P, K and C≥1.
The build has 0 warnings. `make test` gives 86/86 and `tests/run_sanitizers.sh all` gives 39/39. TSan is clean in all extra configs (3x each, including 32+32 and single-CPU), helgrind/DRD/memcheck are clean, and all three tools flag the negative control. Stress: 1,500 loop runs with 0 failures. 8 hand-made mutants are each caught by the suite.
There is no BLOCKER/MAJOR. There are 5 NITs: CSV param columns vs §5 wording, first-touch/realloc in the timed region (measured as negligible), a weak `ended_early` check, selftest coverage, and the `--threads` vs CSV `threads` meaning.

## Findings

| ID | Severity | file:line | Problem | Suggested fix |
|----|----------|-----------|---------|---------------|
| F1 | NIT | docs/PLAN.md:90, src/buffer.c:584 | §5 still says `buffer` prints "the same columns (unused params are `-`)". The program prints `param2=p=P;k=K`, `param3=m=M;j=J` and `threads=P+K`. This is documented only under Deviations (PLAN.md:272-273). Not a bug, but os-experimenter/`bench.py` must parse key=value here. | Update the §5 bullet for `buffer` (one line), or leave it as is and make sure bench.py/analyze.py follow the Deviations entry. |
| F2 | NIT | src/buffer.c:132-135, 182-183 | Two things run inside the timed region: (a) `xrealloc` when a consumer exceeds twice its fair share, and (b) the first-touch page faults of the ids arrays, which are `xmalloc`ed but never touched before the gate opens. I measured (a) with an instrumented copy in the scratchpad: 0 reallocs in 30 E2-like runs (C=16, (1,4),(4,4),(2,8), M=10000, normal and `taskset -c 0`) and 2 in 10 runs at C=256 P=1 K=8. Doubling makes it amortized O(1) per item, and each copy is at most 2·10⁴·8 B = 160 KB, so it costs microseconds against runs of milliseconds to seconds (≈ 10–50 µs per item at C=1 on this machine). (b) costs ≤ 1 fault per 512 items for every config. **Neither distorts E2.** Neither is a correctness issue: the arrays are private to their consumer. | Optional: `memset` the initial array before `gate_await_ready` (pre-fault), and mention in the report that a realloc can happen in very skewed runs. No change needed for PASS. |
| F3 | NIT | src/buffer.c:141 | The `ended_early` check reads `bb_is_closed()` **after** `bb_get` returned. If main calls `bb_close` between that `bb_get` and the check, an early end (for example from `if` instead of `while`) goes undetected. So the check can miss early ends, but it never reports one falsely: closed is monotone (I3), so `!closed` at the check implies `!closed` at the return. In practice it still works: the `if`-mutant gives `early_ends=3` with C=1 P=K=4 and fails 12/18 matrix runs. | Accept it as a sound but incomplete check (say so in the comment). For an exact check, `bb_get` could return the `closed` value it saw under the lock (for example an out-param in a test build). |
| F4 | NIT | src/buffer.c:310-331, 369-402 | Known limitation (stated by the coder). S2/S3 do not force waiters to block before close. Measured coverage: `INFO S2 … blocked` is non-zero in every run. The `if_get`/`if_put` mutants are **not** caught by `--selftest`, only by the functional matrix. Forcing the order without sleeping or busy waiting needs a test hook (a cond var signalled by `bb_get` after it increments `waits_not_empty`, so main can wait until n waiters are counted). | Optional test hook. Current coverage is acceptable because the matrix and the stress loops catch both mutants. |
| F5 | NIT | src/buffer.c:445, 584 | `--threads T` means P=K=T, so the CSV `threads` column shows 2T. A plot over "threads" that mixes counter and buffer would be off by a factor of 2. | Mention it in the EXPERIMENTS/report axis label (P+K). No code change. |

Coder claims verified:
- `make test` 86/86: **confirmed**.
- `run_sanitizers.sh all` 39/39: **confirmed**.
- The design (while loops, signal under the lock, broadcast both on close, put-after-close returns BB_CLOSED, drain then BB_CLOSED) is **confirmed** at bounded_buffer.c:40-44, 62-69, 53/75 and 86-87.
- The timed region (open gate → join producers → close → join consumers) is **confirmed** at buffer.c:196-205.
- The negative control is **confirmed** for all three tools.
- Mutation claims are **confirmed and extended** (see Tests).

## Correctness argument

**Shared data and protection.**
- `struct bounded_buffer` (`buf[]`, `head`, `tail`, `count`, `closed`, `waits_*`) is protected by `b->m`. Every access in `bb_put`/`bb_get`/`bb_close`/`bb_is_closed`/`bb_wait_stats` holds `m` (bounded_buffer.c:38-55, 60-77, 82-88, 93-96, 101-104). `bb_init`/`bb_destroy` run single-threaded: before `pthread_create` and after all joins.
- The selftest reads `bb.count` directly only in single-threaded sections (buffer.c:345, 359).
- `gate` has its own mutex and was already reviewed in A1.
- `struct producer/consumer` are written by their own thread and read by main only after `pthread_join`. Hot-loop state (`n`, `cap`, `ids`, `rng`, `rejected`) is kept in locals and stored once at the end, so there is no false sharing in the loop.
- `cfg` and `s.items`/`s.jitter_ns` are read-only after creation. `pthread_create` gives the happens-before for them.

**Invariants (hold whenever `m` is free):**
- I1: 0 ≤ count ≤ C.
- I2: the items are `buf[head..head+count-1 mod C]`, oldest first, and tail = (head+count) mod C.
- I3: `closed` goes only from 0 to 1.
- I4: no enqueue after closed.

`bb_put` enqueues only on loop exit with `!closed`. Then `count < C` holds, so slot `tail` is free (I1, I2), and I4 holds. `bb_get` dequeues only when `count > 0`. Both restore I1 and I2 before unlocking. Every slot is written once before it is read once, so each item is handed out exactly once and in FIFO order.

**Why one signal per state change suffices (no lost wake-up, several producers and consumers waiting).** I use the consumer side here; the producer side is symmetric with free slots `C−count` and `not_full`. Let W be the number of consumers blocked in `pthread_cond_wait(not_empty)` that are not yet woken, and S the number of consumers that are woken (by signal, broadcast or spuriously) but have not yet re-acquired `m`. Claim, whenever `m` is free:

> **J: min(count, W + S) ≤ S**, that is, if items are present and consumers are blocked, there are at least as many pending wake-ups as items (or all waiters are already woken).

J holds initially (count = 0). Each step under `m`:
- (a) **put**, with signal while holding `m`. All W waiters are truly blocked, because `pthread_cond_wait` releases `m` atomically with blocking, and POSIX wakes at least one of them. If W > 0: count+1, S+1, W−1, and since W > 0 the old J gave count ≤ S, so count+1 ≤ S+1. If W = 0: J reads min(count+1, S) ≤ S, which is trivially true.
- (b) **get by a running (non-woken) consumer** ("stealing"): count−1, and J is preserved because the left side can only shrink.
- (c) **woken consumer re-acquires `m`**: S−1. It either takes an item (count−1, J preserved because min(c−1, W+S−1) ≤ S−1 follows from min(c, W+S) ≤ S), or finds count = 0 and waits again (W+1). J then reads 0 ≤ S−1, which is true.
- (d) **a consumer starts waiting**: only when count = 0, so J reads 0 ≤ S.
- (e) **spurious wake-up**: W−1, S+1, and J is preserved.
- (f) **get signals `not_full`**: this does not touch consumer state.
- (g) **close**: broadcast moves all W into S, and from then on no consumer blocks again (the predicate contains `!closed`).

So whenever an item sits in the buffer while a consumer is blocked, some woken consumer is still on its way to `m`. It either takes that item or, if a stealer took it, goes back to waiting, and J still holds for the rest. No item can be stranded next to a sleeping consumer. The argument requires the two condition variables to be **homogeneous**: only consumers wait on `not_empty` and only producers on `not_full` (bounded_buffer.h:7-8). With one shared condition variable, a signal could wake a producer instead of a consumer, and J would fail. That is the classic reason for needing broadcast. Close needs broadcast because it changes the predicate for **all** waiters at once. Mutants confirm this: `signal` on close fails 12/18 matrix runs with K > 1 (hang → timeout) and 3/3 selftests.

**Termination.** Producers finish (consumers make progress by J). Main joins them, then calls close, which sets closed and broadcasts. Every consumer then finds the buffer closed. By I4 count only decreases, so it drains the rest and gets `BB_CLOSED`. No consumer gets `BB_CLOSED` while count > 0 (buffer.c checks count first at bounded_buffer.c:66). Put after close returns `BB_CLOSED` without storing, including for a producer that was blocked on a full buffer (loop exit via closed, then reject at :44).

**C = 1, many threads.** States are count ∈ {0, 1}: producers wait only at count = 1, consumers only at count = 0. J and its producer mirror hold for any number of waiters. Runs: P/K = 1/64, 64/1, 128/128, 1024/1024 at C = 1, M = 50, normal and `taskset -c 0`, all ok=1. 200x C=1 P=K=32 also passed. No deadlock is possible: there is a single lock, and the condvar wait releases it.

**Verification logic (buffer.c:211-253).**
- `seen[total]` covers every id in [0, P·M). `missing` counts zeros, `duplicates` counts >1 (it saturates at 255, but any >1 fails), `out_of_range` is checked separately, and `consumed == total`.
- FIFO per (consumer, producer): producer p enqueues its ids in increasing order, and dequeues are serialized by `m` from a FIFO ring, so p's ids leave the buffer in increasing order globally. Any subsequence, such as one consumer's, is therefore increasing. The check holds for every K.
- The `if_put` mutant (overflow/overwrite) triggers missing, duplicates and FIFO violations at the same time.

**Timing.** The timed region (buffer.c:196-205) starts after `gate_await_ready`, so all threads exist and are parked. It excludes thread creation, verification and I/O. It contains gate open, the workload, close and the drain. Output comes after it (buffer.c:583-600). See F2 for allocation effects.

**fflush in counter.c:289-292.** This is correct. It runs after the `printf` of the rep and outside `run_once`'s timed region, and every worker of that rep is already joined. A failing `fflush` returns 1 (an output error counts as a check failure). Removing the final `fflush` loses nothing: reps ≥ 1, so the last line is flushed in the loop, and `return` from main flushes anyway. It fixes A1 R2-1 as suggested (not in `die_pt`). Same pattern in buffer.c:599-600.

**Sheet compliance.**
- `grep` for barrier/spin/rwlock/sem/omp/thread/atomic_wait/futex in `src/` finds only comments in `spinlock.*` (A5).
- There are no atomics outside spinlock (A5 files).
- The only `nanosleep` is `simulate_work_ns` (common.c:118), used only by `--jitter-us` (buffer.c:97-101), never for ordering.
- No busy waiting: every wait is `pthread_cond_wait` in `while`.
- Every pthread/alloc call goes through CHECK_PT/x*alloc.
- All threads are joined (buffer.c:199-203, 326-327), all mutex/cond are destroyed (bb_destroy, gate_destroy), and memcheck reports 0 bytes in use.

## Tool results

| Command | Result |
|---------|--------|
| `make clean && make` | 0 warnings (`-Werror`); `make debug tsan` 0 warnings |
| `make test` | **86 passed, 0 failed** |
| `bash tests/run_sanitizers.sh all` | **39 passed, 0 failed**. Intended races detected: tsan counter race (exit 66), tsan bb_race_control (exit 66), helgrind+drd counter race, helgrind+drd bb_race_control |
| TSan (`setarch -R`, `halt_on_error=1 second_deadlock_stack=1`) extra configs, 3x each: C=1 8/8 M=500; C=1 1/16 M=2000; C=1 16/1 M=300; C=3 5/7 M=400 j=5 reps=3; C=1 1/30 M=2 | 15/15 rc=0, 0 `WARNING: ThreadSanitizer` |
| TSan `--selftest` under `taskset -c 0` ×3; TSan C=1 32/32 M=50 ×3 | 6/6 rc=0, no warnings |
| `valgrind --tool=helgrind --error-exitcode=9 build/debug/buffer --capacity 1 --producers 3 --consumers 5 --items 60 --reps 2` | rc=0, 0 errors |
| same with `--tool=drd --check-stack-var=yes` | rc=0, 0 errors |
| same with memcheck `--leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all` | rc=0, "in use at exit: 0 bytes in 0 blocks", 0 errors |
| drd C=1 P=1 K=12 M=5 (idle consumers); helgrind C=2 P=6 K=1 M=40 | rc=0 / rc=0 |

No A5 code is involved, so there are no helgrind/DRD false positives to classify.

## Tests run

| Stress | Iterations | Failures |
|--------|-----------:|---------:|
| release C=1 P=K=4 M=2000, seed i | 300 | 0 |
| release `--selftest` | 200 | 0 |
| oversubscribed (8 CPUs, 64 threads = 8P) C=1 P=K=32 M=100 | 200 | 0 |
| `taskset -c 0` C=1 P=K=4 M=200 jitter 0..2 µs | 200 | 0 |
| `taskset -c 0` `--selftest` | 200 | 0 |
| C=1, P/K ∈ {1/64, 64/1, 128/128, 1024/1024}, normal + `taskset -c 0` | 8 | 0 |

Every loop ran each case under `timeout 30`, so a hang would have counted as a failure.

**Mutation testing.** Copies were made in the scratchpad, `src/` is untouched. Each mutant ran `--selftest` ×3 and the E2 matrix C ∈ {1,2,16} × 6 (P,K) at M=2000, timeout 10 s.

| Mutant | selftest failed | matrix failed | caught by |
|--------|----------------:|--------------:|-----------|
| `if` instead of `while` in bb_get | 0/3 | 12/18 | early_ends (e.g. 3) / hang |
| `if` instead of `while` in bb_put | 0/3 | 12/18 | missing/duplicates/fifo |
| close: `signal` instead of broadcast on not_empty | 3/3 | 12/18 | hang → timeout |
| close: `signal` instead of broadcast on not_full | 3/3 | 0/18 | selftest S3 (producers blocked at close) |
| no closed check in bb_put | 3/3 | 18/18 | S1, post-close put |
| bb_get: `if (closed)` instead of `if (count == 0)` (no drain) | fails S1/S3/S4 | (not needed) | selftest |
| bb_get without signal(not_full) | – | C=1 P=K=4 M=2000: rc=124 (hang) | lost wake-up → `timeout` |
| close without broadcast(not_empty) | – | C=1 P=1 K=4 M=100: rc=124 (hang) | consumers never woken → `timeout` |

Every mutant is caught by `make test`. The `if` mutants need contention, which the matrix provides and the selftest does not (F4). The last two mutants were also run in the full ×3/×18 loop, but they hang until the timeout, so only the direct probes are listed.
