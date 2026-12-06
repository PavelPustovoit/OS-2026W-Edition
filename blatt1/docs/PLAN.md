# Development plan – OS Übungsblatt 1 (Nebenläufigkeit mit POSIX Threads)

Due: **06.12.2026, 24:00 MEZ**, as a pull request against `syssoft-os/OS-2026W-Edition`.
Work alone: group work is not allowed. You will present the solution in a 5–10 minute meeting, so you must
be able to explain every synchronization decision yourself (see §8).

---

## 1. Task analysis (summary of the sheet)

| # | Topic | Points | Must deliver | Must explain |
|---|-------|--------|--------------|--------------|
| A1 | Shared counter | 2 | T threads × N increments; variants: **race** (unprotected), **mutex** (lock on every increment), **local** (thread-local count + safe merge); check against T·N; compare mutex vs local over T | data race, undefined behaviour, contention; why a correct-looking `race` result proves nothing; why `race` timing is not a valid baseline |
| A2 | Bounded buffer | 2 | FIFO ring buffer, capacity C, P producers / K consumers, 1 mutex + condition variables; `close()` after all producers have finished; remaining items are drained, then all consumers end; defined behaviour of `put` after close; unique IDs, each consumed **exactly once**; tests with C=1 and various P/K | wait predicates, re-check after wake-up (spurious wake-ups, stolen wake-ups), broadcast on close |
| A3 | Account transfers | 2 | integer balances, **one mutex per account**; check + debit + credit atomic; no negative balance; sum preserved; deadlock-free lock strategy; per-thread RNG seeded from thread id; fixed number of proposals per thread, independent of success; invariant check after join; **deadlock demo** with bad lock order | why the order is deadlock-free (Coffman: break circular wait); how a consistent global snapshot is possible during transfers |
| A4 | Reusable barrier + grid | 2 | A: mutex+cond barrier, fixed n ≥ 1, reusable over many rounds; tests: many short rounds, uneven speeds, n=1. B: Jacobi 4-neighbour averaging on 2 buffers, constant borders, row partition, compute → barrier → thread 0 swaps → barrier; threads without rows still take part; compare to sequential reference (tolerance); speed-up over grid size × threads | separation of rounds (generation counter) when fast threads re-enter; cost of synchronization |
| A5 | Busy waiting | 2 | A: atomic spinlock, tested with the A1 counter. B: reusable spin barrier replacing the A4 barrier (same grid, same partition, 2 barriers per iteration). C: experiments spin vs blocking: balanced/unbalanced work, short/long phases, threads <, =, > logical CPUs; wall **and** process CPU time; document cores | memory order choice; why grid writes and the swap are visible after the barrier; cache-coherence traffic; load imbalance; scheduler; spinning on a preempted thread |

Rules that apply to all tasks: check return values, end threads in order, free resources, busy waiting only
in A5, no synchronization by sleeping, ThreadSanitizer / Helgrind / DRD where available, timing without a
race detector, median + spread over repeated runs, document hardware, OS, compiler, flags and parameters.
Report: about 3–5 pages, plus source code and build/run instructions.

---

## 2. Architecture decisions

* **C11 + Makefile.** Small, transparent, and every flag is visible in the report.
* **One binary per topic, variants chosen by `--variant` / `--barrier`.** The spin vs blocking comparison in
  A5-C then runs the *identical* workload code: only the synchronization primitive differs.
  * `counter` covers A1 and A5-A: `--variant race|mutex|local|spin`
  * `buffer` covers A2
  * `bank` covers A3: `--lock-order ordered|naive`
  * `barrier_test` covers A4-A and the A5-B correctness test: `--barrier cond|spin`
  * `grid` covers A4-B and A5-B/C: `--barrier cond|spin`
* Synchronization primitives are small modules with a header, so they can be reviewed and tested on their
  own: `barrier.{h,c}`, `bounded_buffer.{h,c}`, `spinlock.{h,c}`, `spin_barrier.{h,c}`.
* `common.{h,c}`: `CHECK_PT(call)` (aborts with file:line and `strerror`), `xmalloc`/`xcalloc`,
  `now_wall()`, `now_cpu()`, option-parsing helpers, `nproc_online()`, and `simulate_work(ns)`
  (busy arithmetic loop or `nanosleep`, used only for *work simulation*).

## 3. Repository layout (submission folder)

```
blatt1/                      <- this folder; your PR adds only this
├── CLAUDE.md, .claude/      <- agent tooling (decide yourself whether to keep it in the PR)
├── Makefile
├── README.md                <- build & run instructions (written by os-documenter)
├── src/
│   ├── common.h/.c
│   ├── counter.c                         (A1, A5-A)
│   ├── bounded_buffer.h/.c, buffer.c     (A2)
│   ├── bank.c                            (A3)
│   ├── barrier.h/.c, barrier_test.c      (A4-A)
│   ├── grid.c                            (A4-B, A5-B)
│   ├── spinlock.h/.c, spin_barrier.h/.c  (A5)
├── tests/run_tests.sh       <- functional test matrix (exit≠0 on failure)
├── tests/run_sanitizers.sh  <- TSan + Helgrind/DRD + memcheck
├── scripts/env_info.sh      <- hardware/OS/compiler -> results/env.txt
├── scripts/bench.py         <- runs the DoE in docs/EXPERIMENTS.md -> results/raw/*.csv
├── scripts/analyze.py       <- median/IQR tables + plots -> results/summary, results/plots
├── results/                 <- raw/, summary/, plots/, env.txt, RUNLOG.md, logs/
├── report/report.md         <- German report -> report.pdf (pandoc)
└── docs/ PLAN.md, EXPERIMENTS.md, STATUS.md, reviews/
```

## 4. CLI contract (shared by coder, checker and experimenter)

Every program accepts `--help`, `--threads T`, `--reps R` (repeat the timed region R times and print R
CSV lines, default 1), `--csv` (benchmark mode: print the CSV lines only), `--seed S` where randomness
is used. Further options:

| Program | Options |
|---------|---------|
| `counter` | `--variant race\|mutex\|local\|spin`, `--n N` (increments per thread) |
| `buffer` | `--capacity C`, `--producers P`, `--consumers K`, `--items M` (per producer), `--jitter-us J` (random work 0..J µs per op, simulation only) |
| `bank` | `--accounts A`, `--initial B`, `--transfers X` (proposals per thread), `--max-amount M`, `--lock-order ordered\|naive`, `--audit` (snapshot thread checks the sum while transfers run), `--deadlock-timeout S` (watchdog for the naive demo only) |
| `barrier_test` | `--barrier cond\|spin`, `--rounds R`, `--jitter-us J` |
| `grid` | `--barrier cond\|spin\|none` (`none` = sequential reference only), `--size N` (N×N incl. border), `--iters K`, `--imbalance F` (thread 0 computes its block F times; idempotent, so the result is unchanged), `--work W` (extra synthetic work per cell row; makes phases longer), `--tol 1e-9`, `--no-verify` |

Exit codes: 0 = all built-in checks passed, 1 = a check failed (or a deadlock was detected in the demo), 2 = usage error.

## 5. CSV schema (one line per timed repetition, no header; the header lives in `scripts/bench.py`)

```
prog,variant,threads,param1,param2,param3,rep,wall_s,cpu_s,ok
```
* `counter`: param1 = N, param2 = –, param3 = –
* `grid`: param1 = size, param2 = iters, param3 = `imb=F;work=W`
* `buffer`: variant = `cond`, threads = P+K, param1 = C, param2 = `p=P;k=K`, param3 = `m=M;j=J`
* `bank`: variant = `ordered|naive`, threads = T (workers; the auditor is not counted), param1 = A,
  param2 = X (proposals per thread), param3 = `b=B;m=M;audit=0|1`
* `barrier_test`: variant = barrier (`cond|spin`), threads = T, param1 = R (rounds), param2 = J (jitter µs),
  param3 = `verify=0|1;spur=U|off` (verify=0: one barrier per round, no checks except the serial count;
  spur = period of the test-only spurious-wake-up injector)
* `grid`: variant = barrier (`none|cond|spin`); for `none` threads = 1
* `ok` = 1 if the run's correctness check passed. The analysis **drops and reports** rows with `ok=0`.

## 6. Design per task (with the correctness arguments the report needs)

### A1 – `counter`
* `race`: `shared++` on a shared `long`, no lock. With `-O2` the compiler may turn the loop into a single
  `+= N`, which hides the lost updates. Make the race visible with `volatile long` for the demo; note in
  the report that this is still UB and that `volatile` provides no atomicity. Run with T ∈ {2,4,8} and print
  the expected and actual values plus the lost updates. A correct result in one run proves nothing.
* `mutex`: lock / `++` / unlock on every increment. Invariant: `shared` is accessed only while the mutex is
  held, so the increments are serialized and the result is exactly T·N.
* `local`: each thread counts in a local (stack/register) variable, then adds it once to `shared` under the
  mutex (a second option is returning it through `pthread_join`; the join gives happens-before). There is
  no false sharing because there is no per-thread array written in the hot loop.
* `spin` (A5-A): same as `mutex`, using `spinlock_lock/unlock`.
* Check: `result == T*N`, otherwise exit 1.

### A2 – `bounded_buffer` + `buffer`
* State: `buf[C]`, `head`, `tail`, `count`, `closed`, `mutex`, `not_full`, `not_empty`.
* `bb_put(b, item)`: lock; `while (count == C && !closed) wait(not_full)`; if `closed` then unlock and
  **return `BB_CLOSED`** (the item is rejected and the caller keeps ownership; this is the defined
  behaviour after close); else enqueue, `signal(not_empty)`, unlock, return `BB_OK`.
* `bb_get(b, &item)`: lock; `while (count == 0 && !closed) wait(not_empty)`; if `count == 0` (so closed
  and empty) then return `BB_CLOSED`; else dequeue, `signal(not_full)`, return `BB_OK`.
* `bb_close(b)`: lock; `closed = 1`; **broadcast both** conditions; unlock. The broadcast is needed
  because many consumers may wait and all of them must see the termination condition.
* Main: start K consumers and P producers → join producers → `bb_close` → join consumers.
* IDs: `id = p * M + i`. Each consumer records its IDs in a private array. After the joins, main counts
  every id in `seen[P*M]`; every count must be exactly 1, and the total must be P·M. Also check FIFO per
  producer when K=1 (ids of one producer arrive in increasing order).
* Extra test: `put` after `close` returns `BB_CLOSED`.
* Explain: `while` and not `if` (spurious wake-ups; another consumer can take the item before this one
  gets the lock); `signal` vs `broadcast`; the predicate is evaluated under the mutex.

### A3 – `bank`
* `struct account { long balance; pthread_mutex_t m; }` (pad to 64 B to avoid false sharing).
* Strategy: **global lock order by account index** (lock `min(from,to)` first). Circular wait is impossible,
  because every thread acquires locks in increasing index order, so no cycle can exist in the wait-for
  graph (it would need some edge from a higher to a lower index).
* Transfer: lock both; `if (from.balance >= amount) { from -= amount; to += amount; ok++ } else rejected++`;
  unlock in reverse order.
* RNG: own `xorshift64*` (or `rand_r`) per thread, `seed = base_seed ^ (0x9E3779B97F4A7C15 * (tid+1))`.
  For each proposal: draw `from`, draw `to ≠ from` (redraw loop, or `to = (from + 1 + r % (A-1)) % A`),
  draw `amount ∈ [1, M]`. The draws never depend on the outcome. Option `--dump-proposals` prints the
  proposal list of one thread to show it is reproducible.
* Checks after join: Σ balance == A·B; all balances ≥ 0; ok + rejected == T·X.
* `--lock-order naive`: lock `from` then `to`. Demo setup: A=2, T=2, many transfers, so opposite
  directions deadlock. The **watchdog** (main waits on a "done" condition with `pthread_cond_timedwait`)
  reports `DEADLOCK suspected after S s` and exits with 1 via `_exit` (threads cannot be joined). This is
  *detection only, not synchronization*: say so in the report. A gdb `thread apply all bt` excerpt makes
  good evidence.
* `--audit`: an auditor thread periodically locks **all** accounts in index order (the same global order,
  so it stays deadlock-free), sums them, asserts the sum is A·B, and unlocks. This is a consistent snapshot:
  while it holds all locks no transfer is half done. Alternatives for the report: a global rwlock-like
  scheme (writers = auditor), or a sequence-number snapshot.

### A4-A – `barrier` (mutex + cond, generation counter)
```
wait(b): lock; gen = b->generation;
         if (++b->count == b->n) { b->count = 0; b->generation++; broadcast; ret = SERIAL; }
         else while (gen == b->generation) cond_wait;
         unlock; return ret;
```
* Separation of rounds: a waiter leaves only when *its* generation has ended. A fast thread that re-enters
  round r+1 increments the fresh `count` (reset by the last arriver) and waits for generation r+1, so it
  cannot be confused with waiters of round r. Spurious wake-ups are absorbed by the `while`.
  n = 1 works: the thread is always the last arriver and never waits.
* `barrier_test`: in each round every thread does `arrived++` (under a test mutex), then the barrier, then
  checks `arrived >= (r+1)*n` (nobody left early), then a second barrier, then checks
  `arrived <= (r+1)*n` before the next round starts. Use many rounds (1e5), `--jitter-us` for uneven speeds,
  and n=1.

### A4-B – `grid`
* `double *u[2]` (N×N). `src = u[cur]`, `dst = u[1-cur]`. Both buffers get the same border values
  (e.g. top=1, others=0, or a sin profile) and the inner cells start at 0.
* Rows 1..N-2 are split into contiguous blocks: `lo = 1 + t*(N-2)/T`, `hi = 1 + (t+1)*(N-2)/T`. With
  T > N-2 some blocks are empty, and those threads still call both barriers.
* Iteration: compute own rows into `dst` → `barrier_wait #1` → thread 0: `cur = 1 - cur` → `barrier_wait #2`.
  * Barrier 1 ensures that all writes to `dst` finish before the swap and before anyone reads them.
  * Barrier 2 ensures that everybody sees the new `cur` before computing; nobody writes into a buffer that
    a slow thread is still reading.
  * `cur` is written only by thread 0 between the barriers. The barrier's mutex (or seq_cst atomics in
    A5) creates the happens-before, so `cur` needs no own lock.
* Reference: the same algorithm runs sequentially (`--barrier none`). The parallel result is compared
  max-abs-diff ≤ `tol` (default 1e-9). The arithmetic order per cell is identical, so the expected diff is
  0, but the tolerance is the stated criterion.
* `--imbalance F`: thread 0 recomputes its block F times (idempotent, the result is the same) to create
  deliberate imbalance. `--work W`: extra synthetic FLOPs per row to make phases longer without changing
  the result.
* Timing: only the iteration loop (after thread creation, start released by a barrier). Sequential
  baseline = `--barrier none` (no threads, no barriers).

### A5-A – `spinlock` (C11 atomics)
* `atomic_bool locked`. Lock = **test-and-test-and-set**:
  `while (atomic_exchange_explicit(&l, 1, acquire)) while (atomic_load_explicit(&l, relaxed)) cpu_relax();`
  Unlock = `atomic_store_explicit(&l, 0, release)`. `cpu_relax` = `__builtin_ia32_pause()` on x86,
  `yield` asm on ARM, otherwise nothing.
* Explain: the exchange is an atomic RMW, so only one thread can see 0→1 (mutual exclusion). The release
  store in unlock *synchronizes-with* the acquire exchange of the next owner, so all writes of the previous
  critical section are visible. The inner relaxed read loop spins on the local cache line (Shared state),
  which avoids RFO ping-pong. Option: `-DSPIN_SEQCST` builds everything with `memory_order_seq_cst` as the
  "simple, obviously correct" baseline.

### A5-B – `spin_barrier` (centralized, generation based, no mutex/cond)
```
wait(b): gen = atomic_load(&b->generation, acquire);
         if (atomic_fetch_add(&b->count, 1, acq_rel) == n-1) {
             atomic_store(&b->count, 0, relaxed);
             atomic_fetch_add(&b->generation, 1, release);   // publishes all prior writes
             return SERIAL; }
         while (atomic_load(&b->generation, acquire) == gen) cpu_relax();
```
* Reuse: the count is reset **before** the generation is bumped, so a fast thread that re-enters sees a
  clean count. The waiters of round r exit only when the generation changes. The generation counter is
  64-bit, so wrap-around does not matter.
* Visibility: each thread's grid writes happen before its `fetch_add` (acq_rel). The last arriver
  therefore acquires all of them, then releases them with the generation increment, and every waiter
  acquires that when it sees the new generation. By transitivity everyone sees all grid writes and the
  swap of `cur` (performed between barrier 1 and barrier 2).
* Put `count` and `generation` in separate 64 B cache lines.
* `grid --barrier spin` uses the same compute code, same partition, two barriers per iteration.

## 7. Milestones & schedule (deadline Sun 06.12 24:00)

| When | Milestone | Agent | Done when |
|------|-----------|-------|-----------|
| Day 1 (Fri), 1 h | M0: fork, clone, branch `blatt1-<name>`, copy this kit into `blatt1/`, `make check-tools` | you | tools listed in `docs/STATUS.md` |
| Day 1, 2–3 h | M1: `common`, Makefile, A1 counter (+spinlock skeleton) | os-coder → os-checker | checker PASS |
| Day 1, 2–3 h | M2: A2 buffer | os-coder → os-checker | PASS |
| Day 1/2, 2 h | M3: A3 bank incl. deadlock demo + audit | os-coder → os-checker | PASS |
| Day 2 (Sat), 3 h | M4: A4 barrier + grid | os-coder → os-checker | PASS |
| Day 2, 2 h | M5: A5 spinlock + spin barrier | os-coder → os-checker | PASS |
| Day 2, 2–4 h (runs mostly unattended) | M6: experiments (EXPERIMENTS.md) | os-experimenter | all CSVs, summaries, plots, RUNLOG |
| Day 3 (Sun), 3 h | M7: README + report (3–5 pages) | os-documenter | `report/report.pdf`, final checker pass over the repo |
| Day 3, by 20:00 | M8: **you** read and understand everything, push, open the PR | you | PR URL exists (pushing to the fork alone is not enough) |

Buffer: plan the PR for Sunday afternoon, not 23:59.

## 8. What *you* must own (presentation, 5–10 min)

For each task, be ready to explain the **shared data**, the **invariant**, and the **synchronization
decision** without notes. The documenter writes a one-page cheat sheet `docs/PRESENTATION.md` for this.
Read the code of the four primitives (`barrier.c`, `bounded_buffer.c`, `spinlock.c`, `spin_barrier.c`)
line by line yourself. They are short, and examiners usually ask about exactly these.

## 9. Risks

| Risk | Mitigation |
|------|-----------|
| The work machine is Windows | Use WSL2 (Ubuntu) in VS Code ("WSL" extension). Native Windows has no pthreads/valgrind. On macOS: TSan works, valgrind does not, and `lscpu` must be replaced with `sysctl hw`. |
| `-O2` removes the race in A1 | `volatile` for the race demo, documented |
| The naive deadlock demo does not deadlock quickly | A=2 accounts, T=2, 1e6 transfers, watchdog 5 s. Repeat up to 10× and report the hit rate. |
| Oversubscribed spin runs take forever | Cap total runtime per config (timeout in `bench.py`, e.g. 60 s), record a timeout as a result (it *is* a finding) |
| Noisy machine (laptop, VM) | Fixed CPU governor if possible, AC power, close other apps, ≥ 10 repetitions, median + IQR, record `uptime` load |
| Time pressure | Order of value: correctness + tests (all tasks) > report reasoning > the full experiment matrix. EXPERIMENTS.md marks the *minimal* matrix. |

## Deviations

Decisions made during implementation that PLAN did not fix (M1):
* **Build output**: `build/release/<prog>` (timing), `build/debug/<prog>` (valgrind/gdb), `build/tsan/<prog>`.
  Extra targets: `make tsan-test` (TSan runs of `tests/run_sanitizers.sh`), `make sanitize` (TSan + memcheck/helgrind/drd).
* **TSan on this machine** (WSL2, kernel 6.x) aborts with "unexpected memory mapping" because of high mmap ASLR
  entropy. Every TSan run in the Makefile/scripts goes through `setarch "$(uname -m)" -R` (ASLR off for that process).
* **CSV `rep` column** counts from 0 to R-1.
* **`counter --variant race`** always exits 0 (the check is informational); its CSV `ok` column still reports
  whether the value happened to equal T·N. Text mode prints expected/actual/lost.
* **Start gate** (`struct start_gate` in `common.{h,c}`, mutex + two condition variables): workers park there,
  main waits until all are parked, reads both clocks, then opens the gate. Reused by the later drivers.
* **`counter --variant local`**: without help, `-O2` folds the private loop into `local = n`, so the timed region
  would contain no increments and the time would not depend on N (review A1 F1). The loop body therefore has an
  empty `__asm__ __volatile__("" : "+r"(local))` after `local++`. It is an optimisation barrier only: no
  instruction, no fence, no shared memory, no synchronization. It keeps exactly one register add per iteration, so
  `local` does the same N increments as the other variants and the comparison in E1 measures what it claims
  (avoided lock contention, not compiler deletion). `tests/run_tests.sh` checks that the `local` time at N=1e9 is
  at least 10x the time at N=1e6 (T=1).
* **`parse_long`** accepts decimal integers and exact-integer scientific notation (`1e6`) only; hex and leading
  whitespace are rejected (exit 2).
* **`die_pt` / `die_errno`** end the process with `_exit(1)` (not `exit`), because they can run in a worker while
  other threads are alive and `exit()` must not be called concurrently.

Decisions made during implementation (M2, A2 `buffer`):
* **CSV columns**: `buffer,cond,P+K,C,p=P;k=K,m=M;j=J,rep,wall_s,cpu_s,ok` (variant is always `cond`; threads = P+K;
  param1 = capacity; param2/param3 use the `key=value;key=value` style of `grid`).
* **`--threads T`** is a shorthand for `--producers T --consumers T`; an explicit `--producers`/`--consumers` wins
  regardless of the option order. Limits: P, K <= 1024, C <= 1e6, P*M <= 1e7 (memory of the verification arrays),
  jitter <= 1e6 us. `--seed S` seeds the per-thread jitter PRNG (consumers tid 0..K-1, producers K..K+P-1; the rep
  number is mixed into the base seed).
* **Timed region** includes `bb_close` and the consumers' drain (it is part of the workload): gate open -> join
  producers -> `bb_close` -> join consumers.
* **FIFO check for every K** (stronger than "K = 1" in §6): within the sequence of one consumer the ids of one producer
  must be strictly increasing. This holds for any K because gets are serialized by the mutex and the ring is FIFO.
* **Extra checks per rep**: no consumer may receive `BB_CLOSED` before the buffer is closed (`bb_is_closed()` after
  the loop; catches `if` instead of `while` in `bb_get`, which otherwise loses no items), and after the run
  `bb_put` -> `BB_CLOSED`, `bb_get` -> `BB_CLOSED` on the closed, drained buffer.
* **`--selftest`**: deterministic close-semantics tests (put after close rejected and not stored, FIFO drain after
  close, ring wrap-around, consumers blocked on an empty buffer / producers blocked on a full buffer all return
  `BB_CLOSED` after close, concurrent drain exactly once). Whether a thread was already blocked when close came is not
  controlled (that would need sleeping or extra instrumentation); both orders must give the same result, and the
  self test prints how many calls were really blocked (statistics counters `waits_not_full/not_empty`, kept under the
  mutex, statistics only). Test runs use `timeout`, so a lost wake-up shows up as a failure, not a hang.
* **signal/broadcast are called while holding the mutex** (simplest to argue; no lost wake-up window).
* **Consumer id arrays** are allocated before the timed region (2x the fair share) and grow with `xrealloc` (new
  helper in `common`) only if a consumer gets more than that.
* **Sanitizer negative control** `tests/bb_race_control.c` (test only, built by `tests/run_sanitizers.sh`): an
  intended unlocked read of `bb.count` (stack) and `bb.buf[0]` (heap) that TSan, Helgrind and DRD must report.
* **R2-1 (A1 review)**: `counter` and `buffer` call `fflush(stdout)` after each rep's line, so finished reps survive a
  later `_exit` in `die_pt`.

Decisions made during implementation (M3, A3 `bank`):
* **Module split**: the account primitive (struct, `bank_transfer`, `bank_snapshot`, correctness and deadlock argument)
  lives in `src/accounts.{h,c}`; `src/bank.c` is the driver (proposals, threads, watchdog, checks). Same pattern as
  `bounded_buffer` / `buffer`, so the primitive can be reviewed on its own and linked into the negative control
  `tests/bank_race_control.c`. Accounts are `_Alignas(64)` (one cache line each), allocated with the new helper
  `xaligned_alloc` (C11 `aligned_alloc`) in `common`.
* **CSV columns**: `bank,ordered|naive,T,A,X,b=B;m=M;audit=0|1,rep,wall_s,cpu_s,ok` (also in §5).
* **Same proposals in every rep**: the per-thread seed is `rng_seed_for_thread(--seed, tid)` without the rep number, so
  all reps run identical proposal lists and differences between reps (ok count, time) come from the interleaving only
  (E3a). The proposal list of a thread depends only on (seed, tid, A, M), not on T, B, the lock order or outcomes.
* **`--dump-proposals TID`** records the proposals of thread TID during the real (rep 0) run in a private array and
  prints them after the timed region (`proposal tid=.. i=.. from=.. to=.. amount=..`). Not allowed with `--csv`;
  X <= 1e7.
* **`to != from`** is drawn without a redraw loop: `to = (from + 1 + r % (A-1)) % A` (fixed number of draws).
* **Done monitor + watchdog**: workers increment `finished` under `done_m` and broadcast `done_cv`; main waits for
  `finished == T` (instead of joining directly) so that `--deadlock-timeout S` can use `pthread_cond_timedwait`
  (CLOCK_REALTIME, the default clock of a condition variable; `pthread_condattr_setclock` is avoided because it is
  outside the allowed `pthread_cond_*` API). On timeout main prints `DEADLOCK suspected ...`, shows which of the first
  16 accounts are locked (`pthread_mutex_trylock` -> EBUSY) and calls `_exit(1)`. Detection only. Default `S`: 0 (off)
  for ordered, 5 s for naive; `--deadlock-timeout 0` switches it off explicitly (used for the gdb backtrace).
  `--deadlock-timeout` accepts fractional seconds; `make test` uses a 0.2 s watchdog on a long ordered run to exercise
  the detection path deterministically.
* **Auditor pacing (`--audit-us U`, default 1000)**: the auditor waits on `done_cv` with a deadline U µs ahead; the
  timeout only sets the snapshot period (U = 0: back-to-back snapshots). It also takes one final snapshot after all
  workers finished. The auditor is part of the timed region when `--audit` is given (`audit=1` in the CSV).
* **Low-water mark `lowest` per account** (under the account lock, updated after each debit): "no negative balance"
  is checked at every instant, not only in the final state. Mutation testing showed why: a check outside the locks
  overdraws accounts transiently, but later credits repair them, so the final `min >= 0` alone missed it (only the
  auditor caught it); with `lowest` it fails 10/10 runs.
* **Done monitor uses broadcast** (main and the auditor wait on the same condition). `make test` checks that a run with
  a 1 s snapshot period still ends within 0.5 s (a `signal` would leave main or the auditor waiting).
* **Extra checks**: T = 1 is deterministic, so its final balances and ok count are compared with a sequential replay of
  the same proposals (no threads, no locks). `bank_destroy` would fail with EBUSY (exit 1) if any account were still
  locked (catches a missing unlock).
* **Sanitizers**: TSan's deadlock detector supports at most 64 mutexes held at once by one thread and the auditor holds
  all A: TSan audit runs use A <= 32, one A = 200 run sets `detect_deadlocks=0`. Negative controls: naive order with
  T = 1 (TSan: lock-order-inversion, Helgrind: lock order violated) and `tests/bank_race_control.c` (unlocked read of
  balances; TSan, Helgrind, DRD).
* **Deadlock demo** (`tests/deadlock_demo.sh`, not in `make test`): RUNS naive runs (A=2, T=2, X=1e6, watchdog
  TIMEOUT_S) + RUNS ordered control runs, each bounded by `timeout`; `BT_LOG=path` saves a gdb `thread apply all bt`
  (the demo runs as gdb's child because Yama `ptrace_scope=1` forbids attaching; the script stops it with SIGUSR1).
* **Helgrind false positive in glibc's `pthread_cond_timedwait` (review A3 F1)**: when the auditor's timed wait on
  `done_cv` really times out, glibc's `__pthread_cond_wait_common` makes an internal signal call on the condition
  variable while the waiter's mutex is released, and Helgrind reports `pthread_cond_{signal,broadcast}: dubious:
  associated lock is not held by any thread` (about every second run of `bank T=3 A=16 --audit --audit-us 0`). The
  program's only signalling call on `done_cv` is the broadcast in `worker_main`, made while `done_m` is held, so this
  is a tool/libc artefact. `tests/helgrind.supp` suppresses exactly this kind (`Helgrind:Misc` with
  `pthread_cond_timedwait*` on the stack); `tests/run_sanitizers.sh` passes it to Helgrind runs only. `Helgrind:Race`
  and `Helgrind:LockOrder` are not affected: the negative controls (counter race, `bank_race_control`,
  `bb_race_control`, naive lock order) are run with the same suppression file and must still be reported.
  The watchdog message now says `LOCKED at this instant` (a lock seen by trylock may belong to a running worker).

Decisions made during implementation (M4, A4 `barrier` / `barrier_test` / `grid`):
* **Barrier selection (prepared for M5)**: `barrier_test.c` and `grid.c` have `enum barrier_kind` (`BK_COND`, grid also
  `BK_NONE`) and one small dispatch function each (`test_barrier_wait`, `grid_barrier_init/wait/destroy`) with a
  `switch`. M5 only adds `BK_SPIN` + `"spin"` to the name table, a `struct spin_barrier` field and one `case` per switch.
  Until then `--barrier spin` is a usage error (exit 2). `barrier.c` has no atomics and no spinning.
* **`barrier_wait` returns `BARRIER_SERIAL_THREAD` (1)** to the last arriver of each round, 0 otherwise. `barrier_test`
  checks that the sum of serial returns equals the number of barrier rounds. `barrier_init` with n < 1 aborts (exit 1).
* **`barrier_test` check**: per round `arrived++` (test mutex) -> wait #1 -> check `arrived == (r+1)*T` (exact,
  stronger than the >= / <= pair in §6; see the header of `barrier_test.c` for why it is exact) -> wait #2. Jitter
  (`--jitter-us`) is applied before both waits. `--no-verify` = one barrier per round, nothing else (E4a timing).
* **Simulated spurious wake-ups (`--spurious-us U`, test only, cond only)**: an injector thread broadcasts the barrier's
  condition variable (holding its mutex) every ~U µs, paced by `pthread_cond_timedwait` on a stop condition (the
  timeout only sets the period, like the A3 auditor). glibc's condvar almost never wakes spuriously, so without this the
  `if`-instead-of-`while` mutant would pass every test. The injector reaches into `struct barrier` on purpose.
  The injector's stop and join are outside the timed region; spur runs are not for timing.
* **Round counts in `make test`**: on the WSL2 development machine one barrier crossing costs ~50 µs (T=2) to ~1 ms
  (T=16), and glibc's own `pthread_barrier_wait` measured the same in a scratch program (not part of the submission).
  `make test` therefore uses 1e5 rounds for n = 1, 2 and 1e4 / 4e3 rounds for n = P / 2P; `LONG=1 make test` runs 1e5
  for every n. `A4_TIMEOUT` (default 120 s) bounds every A4 run; mutation testing uses 15 s.
* **Grid border**: top row 1.0, left column 0.5 (rows 1..N-1), rest 0.0, inner cells 0.0; identical in both buffers.
  Checks after the timed region: max |u - reference| <= tol (the reference is a plain sequential run without
  `--work`), border cells unchanged in both buffers, inner cells in [0, 1] (maximum principle; also catches NaN).
  `--no-verify` skips only the reference. Limits: 3 <= N <= 4096, K <= 1e9, F <= 1000, W <= 1e7, T <= 1024.
* **`grid --barrier none`**: sequential run in the main thread (no threads, no gate); reports threads = 1 and ignores
  `--threads` and `--imbalance` (there is no thread 0 block); `--work` applies (same useful work as the parallel run).
* **`--work W`**: W integer multiply-adds per computed row on a private register, kept by an empty
  `__asm__ __volatile__("" : "+r"(acc))` (same optimisation barrier as `counter --variant local`); `--imbalance F`
  repetitions are separated by `__asm__ __volatile__("" ::: "memory")` (compiler barrier, no instruction). `make test`
  checks that time grows with K, F and W (>= 3x), i.e. -O2 does not fold the work away.
* **`grid` arrays** are allocated with `xmalloc` and fully initialized by main (pre-touched) before the threads are
  created; `-lm` is linked for `fabs`/`NAN`.
* **Negative control** `tests/grid_race_control.c` (test only, built by `tests/run_sanitizers.sh`): the grid loop
  WITHOUT barrier #2 -> race on `cur` and the grids, which TSan, Helgrind and DRD must report.
* **Second Helgrind suppression** (`glibc-cond-wait-internal-signal` in `tests/helgrind.supp`): with the injector's
  extra broadcasts, a waiter inside glibc's `pthread_cond_wait` sometimes makes an internal signal call
  (`__pthread_cond_wait_common`, pthread_cond_wait.c:599) while its mutex is released; Helgrind reports `associated
  lock is not held by calling thread`. The entry is anchored on the interceptor frame directly followed by
  `__pthread_cond_wait_common`, so a program-side signal without the lock is still reported.

Decisions made during implementation (M5, A5 `spin_barrier` + wiring, A4 review fixes):
* **`spin_barrier`** exactly as §6 A5-B: `count` (`atomic_int`) and `generation` (`_Atomic uint64_t`) each `_Alignas(64)`
  (own cache line, struct = 128 B); the read-only `n` shares the generation line. `spin_barrier_wait` returns
  `SPIN_BARRIER_SERIAL_THREAD` (1) to the last arriver; `barrier_test` maps it to `BARRIER_SERIAL_THREAD`, so the
  serial-count check is the same for both barriers. `-DSPIN_SEQCST` switches the spin barrier to seq_cst as well
  (same macro as `spinlock.c`; `make clean && make EXTRA_CFLAGS=-DSPIN_SEQCST`). The spinlock of M1 already matched §6 A5-A and is unchanged.
* **Spin loop**: only `cpu_relax()` (x86 PAUSE / ARM YIELD, a CPU hint), **no `sched_yield`**: a waiter keeps its
  CPU, which is exactly what E5 measures (H4). Consequence: with T > CPUs (or `taskset -c 0`) a barrier crossing
  costs about one scheduler time slice (measured ~5 ms on the WSL2 machine, T = 2P), so oversubscribed and
  single-CPU spin tests use few rounds (`make test`: n = 2P with 50 rounds, grid T > P with 10 iterations,
  `taskset -c 0` with 20 rounds / 10 iterations).
* **Analysis tools for the spin paths**: TSan only (it models C11 atomics). Helgrind/DRD do not and report false
  positives, so `run_sanitizers.sh` skips them for `--barrier spin` (memcheck still runs). The test-only program
  `tests/spin_race_control.c` runs one harness (plain data handed over through the barrier / a plain counter under
  the lock) with the real primitives (TSan must stay silent) and with relaxed-only copies (TSan must report a data
  race), so TSan's silence on the real code is meaningful.
* **A4 review F1**: `barrier_test --spurious-us` now needs U >= 1 (0 is a usage error, exit 2): with an already
  expired deadline the injector would poll, i.e. busy-wait outside A5. Tests use U = 1 instead of 0.
* **A4 review F2**: the grid max-diff loop now really keeps a NaN (`isnan(d) || d > md`); the comment was wrong.
