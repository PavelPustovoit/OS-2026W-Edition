# Review A3 – 2026-12-06 – Verdict: PASS

Reviewed commit: 06d7d52 (blatt-PavelPustovoit). Round 2. This round re-checks the round-1 fixes and runs a full regression. Round 1 (71c9633, FAIL) and its `## Coder response` are kept below as history. The bank logic did not change between rounds (only the message string at bank.c:237), so the round-1 correctness argument still applies.

## Summary (3 lines)
F1 is fixed. The Helgrind suppression is narrow and applies to Helgrind only. The formerly flaky check passed 14/14 with the exact suite command, and the false positive still appears without the suppression (1/4), which shows the suppression is what makes the difference.
F2 and F4 are fixed. The signal-instead-of-broadcast mutant now gives a FAIL line and reaches the summary (`136 passed, 1 failed`, exit 1) instead of exiting with 124.
`make test` 137/137, `run_sanitizers.sh all` 59/59 twice, deadlock demo 3/3, 0 warnings. No BLOCKER or MAJOR items are left. Two new NITs (R2-1, R2-2) need no action before the deadline.

## Findings (round 2)
| ID | Severity | file:line | Problem | Suggested fix |
|----|----------|-----------|---------|---------------|
| F1 | – (fixed) | tests/helgrind.supp:12-17, tests/run_sanitizers.sh:22,73,87,103,234 | Verified, see below. | – |
| F2 | – (fixed) | tests/run_tests.sh:209,229,246,250,264 | `|| true` binds to the whole pipeline inside each `$( … )`, so under `pipefail` a failing `bank` now gives a bad value and a FAIL line instead of aborting the suite. Verified with mutant M1 (below). | – |
| F4 | – (fixed) | src/bank.c:237, tests/deadlock_demo.sh:41 | The message is now `LOCKED at this instant` and the demo greps for the new text ("2 of 2 accounts locked"). No other occurrence of the old text outside the review history. | – |
| R2-1 | NIT | tests/run_tests.sh:229-240, 243-247 | The coder's stated gap is **confirmed and is slightly wider than described.** I used a wrapper `bank` that exits 1 without output for `--dump-proposals`, with everything else real. Result: `FAIL bank dump prints X proposals (0 lines)` and `FAIL … differ for another seed / thread`, **but** `PASS bank proposals reproducible` (all six hashes are the md5 of empty input, so they are equal) and `PASS bank proposals in range` (awk counts 0 bad lines in empty input). The suite still fails overall (`132 passed, 5 failed`, exit 1), so a broken dump cannot pass unnoticed. Two checks are vacuous on that path, though. | Optional: in the reproducible check, also require `$d_ref != d41d8cd98f00b204e9800998ecf8427e  -`, and print `n` together with the line count in the range check. |
| R2-2 | NIT | tests/helgrind.supp:16 | Whether the suppression matches depends on how valgrind symbolizes the stack. Here (valgrind 3.18), the Helgrind wrapper frame is unnamed (`obj:…vgpreload_helgrind…`), so misuse at the user's call site is **not** hidden (probe below). If a future valgrind named its wrapper `pthread_cond_timedwait@*`, the `fun:pthread_cond_timedwait*` frame pattern could also match user-side misuse reports such as "called with un-held mutex". | No action needed now. Optional hardening: add `fun:__pthread_cond_wait_common` as the frame directly above `...`, or as frame 1, so that only the glibc-internal path matches. |

F3, F5 and F6 are unchanged as agreed (documentation and experiment items).

## F1 verification: the suppression cannot hide a real race or lock-order report
- **Kind restriction:** the entry is `Helgrind:Misc` only. `Helgrind:Race` and `Helgrind:LockOrder` are different kinds, so they can never match it, whatever the stack.
- **Negative controls run with the suppression file** (`run_sanitizers.sh`, two full runs): `helgrind detects the intended race in counter race`, `… bb_race_control`, `… bank_race_control`, and `helgrind detects the lock-order violation of bank --lock-order naive` all PASS. The suppression is not passed to DRD, memcheck or TSan (it is applied only under `[[ $tool == helgrind ]]` and in the explicit lock-order call).
- **Probe program** (scratchpad `supp_probe.c`, with and without `--suppressions=tests/helgrind.supp`; the results are identical):
  | Probe | Without supp | With supp |
  |-------|-------------|-----------|
  | `pthread_cond_timedwait` with an un-held mutex (Misc, at the user call site) | rc=9, 1 error | rc=9, 1 error (not hidden) |
  | `pthread_cond_signal` by user code without the lock, while a waiter is in `timedwait` (Misc "dubious") | rc=9, 1 error | rc=9, 1 error (not hidden) |
  | Data race on a global, with one side in a thread that came out of `timedwait` (Race) | rc=9, 2 errors | rc=9, 2 errors (not hidden) |

  The user-side misuse is reported with the stack `obj:vgpreload_helgrind…` → `fun:main`. The program's own `pthread_cond_timedwait` frame does not appear there, so the pattern cannot match. Only a Misc report raised **from inside glibc's** `pthread_cond_timedwait` matches, and that is exactly the F1 false positive.
- **The suppression is what fixes the check:** with `-v`, the entry `used_suppression: 1 glibc-cond-timedwait-timeout-internal-signal` was used in 5 of 8 runs. Without the suppression file the same command still fails 1 of 4 times (rc=9, `1 errors from 1 contexts`).
- **Documentation:** the false positive is recorded in PLAN `## Deviations` (M3 list), with its scope and a statement that the negative controls still fire.

## Tool results (command → result, short)
- `make clean && make && make debug tsan` → `grep -cE 'warning:|error:'` = **0**.
- `make test` → `== summary: 137 passed, 0 failed ==` (14.3 s).
- `bash tests/run_sanitizers.sh all` ×2 → `== summary: 59 passed, 0 failed ==` both times, exit 0. Each run had 28 TSan PASS lines, including all 8 bank configs (3× each) and the negative controls `tsan detects the lock-order inversion of bank --lock-order naive (exit 66 expected 66)` and `tsan detects the intended race in bank_race_control (exit 66 expected 66)`. The script runs TSan under `setarch -R`.
- Exact suite command `valgrind --tool=helgrind --error-exitcode=9 --suppressions=tests/helgrind.supp build/debug/bank --threads 3 --accounts 16 --transfers 300 --audit --audit-us 0`: **6/6 rc=0** without `-v`, plus **8/8 rc=0** with `-v` (suppression used in 5 of those 8), plus 2 more passes inside the two suite runs = **16/16 clean**. Control without the suppression: 1/4 rc=9 (the false positive is still there).
- `RUNS=2 TIMEOUT_S=2 bash tests/deadlock_demo.sh` → naive 2/2 `DEADLOCK detected … 2 of 2 accounts locked` (the new text is counted correctly), ordered control 2/2 OK, `== summary: 3 passed, 0 failed ==`.

## Tests run (matrix + counts)
| Run | Config | Iterations | Result |
|-----|--------|-----------|--------|
| `make test` | release | 1 | 137/137 |
| `run_sanitizers.sh all` | TSan + memcheck + helgrind + drd | 2 | 59/59, 59/59 |
| Helgrind bank audit (suite cmd, with supp.) | T=3 A=16 X=300 audit-us 0 | 14 standalone + 2 in suite | 0 fail |
| Helgrind bank audit (without supp., control) | same | 4 | 1 false positive (expected) |
| Suppression probe | 3 misuse/race programs × with/without supp. | 6 | all reported in both cases |
| Mutant M1 (`pthread_cond_signal` at bank.c:181), full `run_tests.sh` in a scratch copy | release | 1 | `FAIL bank audit ends promptly after the last worker (max wall 32.483606722s …)`, `== summary: 136 passed, 1 failed ==`, exit 1, no exit 124 (105 s) |
| F2 gap probe (wrapper `bank` failing on `--dump-proposals`) | release | 1 | `132 passed, 5 failed`, exit 1 (see R2-1) |
| Deadlock demo | RUNS=2 TIMEOUT_S=2 | 1 | 3/3 |

No stress loops were repeated this round: the bank logic is unchanged since round 1 (1100 stress runs, 0 failures).

## Required for PASS
Nothing. R2-1 and R2-2 are optional NITs.

---

# Round 1 (history) – Review A3 – 2026-12-06 – Verdict: FAIL

Reviewed commit: 71c9633 (blatt-PavelPustovoit). Round 1.

## Summary (3 lines)
The bank code (`src/accounts.{h,c}`, `src/bank.c`) is correct. I found no data race, no lock-order violation, no leaked lock and no compliance problem, and the no-circular-wait proof holds (below).
`make test` gives 137/137, and TSan is clean (36 own runs plus the suite). The stress runs (1100 runs, including 4P oversubscription and `taskset -c 0`) had 0 failures. All 6 mutants I ran were caught.
The verdict is FAIL because of one test-infrastructure item. `run_sanitizers.sh all` (`make sanitize`) is **not reproducible**: its Helgrind check "bank T=3 A=16 audit" fails in about 50 % of runs. The cause is a Helgrind false positive inside glibc's `pthread_cond_timedwait`, not a bug in the code (F1, MAJOR). The fix is a 5-line suppression that I have already validated.

## Findings
| ID | Severity | file:line | Problem | Suggested fix |
|----|----------|-----------|---------|---------------|
| F1 | MAJOR | tests/run_sanitizers.sh:223 (run `bank T=3 A=16 audit`, `--audit-us 0`) | Flaky: 3 of 6 identical runs gave `rc=9`. Helgrind reports `pthread_cond_{signal,broadcast}: dubious: associated lock is not held by any thread`, and the stack shows the report comes from **inside glibc**: `__pthread_cond_wait_common (pthread_cond_wait.c:516)` ← `pthread_cond_timedwait` ← `cond_timedwait (bank.c:149)` ← `auditor_main (bank.c:211)`. glibc makes an internal signal call on the ETIMEDOUT path while the waiter's mutex is released. This is a false positive: the program's only signalling call is the broadcast at bank.c:181, made while `done_m` is held (bank.c:179-182). The report appears only when a timed wait really times out: with `--audit-us 1000000` the run was clean 5 of 5 times, and without `--audit` 3 of 3. As it stands, the coder's "59/59" claim is not reproducible, and `make sanitize` will fail at random at the final check. | Add a narrow suppression and pass it to Helgrind only (e.g. `tests/helgrind.supp`; validated: 0 fails in 8 runs of the exact suite command, "suppressed: 1154 from 77"): `{ glibc-cond-timedwait-timeout-internal-signal / Helgrind:Misc / ... / fun:pthread_cond_timedwait* }`. It does not hide `Helgrind:Race` or `Helgrind:LockOrder`, so both negative controls keep working. Record the false positive in PLAN Deviations and in the report (tool limits). Alternative: `--audit-us 1000000` for the Helgrind run only, but that loses coverage of the timeout path. |
| F2 | MINOR | tests/run_tests.sh:209, 229 (`dump()` used at 230-235), 243, 250, 264 | Under `set -euo pipefail` (run_tests.sh:5), a non-zero exit of `bank` inside these command substitutions **aborts the whole suite**. You get no FAIL line, no summary, and the later tests are skipped. I observed this with the signal-instead-of-broadcast mutant: the suite ended with exit 124 right after "PASS bank audit takes snapshots…", because the inner `timeout 60` fired: rep 0 waited for the 30 s watchdog, then a later rep hit the limit. The mutant is still detected (make test exits non-zero), but there is no diagnosis. | Add `|| true` inside each substitution, as you already did at 236 and 261, e.g. `walls=$( { $TO … --csv || true; } | cut … )`. Then the bad value fails the following check and the suite continues. |
| F3 | MINOR | src/bank.c:130-144, 309, 316 | The watchdog deadline uses CLOCK_REALTIME (documented limitation). **Measured on this machine:** within 15 s, CLOCK_REALTIME stepped back 2.485 s against CLOCK_MONOTONIC (WSL2 host time sync). In the signal mutant, a 30 s watchdog wait showed `wall_s = 32.5` (MONOTONIC). A step back only delays detection. A step forward could raise a false "DEADLOCK suspected" (exit 1) in an *ordered* run that has a watchdog. This never affects correctness, because detection only; the defaults are off for ordered and 30 s in `make test` for runs under 1 s. | No code change needed within the allowed API. Mention it in the report (watchdog = detection only, REALTIME can step), and keep ordered timing runs without `--deadlock-timeout` (the default). |
| F4 | NIT | src/bank.c:237 | The message `LOCKED (held by a blocked worker)` is wrong on the false-positive path. In the `make test` watchdog test (ordered, X=1e9, 0.2 s), account 0 is reported "held by a blocked worker", but the worker is running, not blocked. | Say `LOCKED at this instant` and keep the hint line at 242. |
| F5 | NIT | tests/deadlock_demo.sh:41 / EXPERIMENTS E3d | E3d asks for the "time to deadlock", but the demo prints only the process time including the watchdog (always ≈ S). | os-experimenter: report the hit rate and the watchdog S, and state that the time to deadlock is not measured (or that it is ≤ S). |
| F6 | NIT | tests/deadlock_demo.sh:81 | The `sleep "$TIMEOUT_S"` before SIGUSR1 is script-level and only collects evidence. If it is too short, the result is "no backtrace captured", never a wrong PASS or a hang, because gdb is bounded by `timeout $HARD`. Accepted; no change. | – |

No BLOCKER. F1 is the only MAJOR item.

## Correctness argument

### Shared data and protection
| Data | Protected by | Invariant / reason |
|------|--------------|--------------------|
| `acc[i].balance`, `acc[i].lowest` (accounts.h:63-68) | `acc[i].m` | Every access in threaded code holds that mutex: transfer (accounts.c:49-62) and snapshot (accounts.c:69-81). Main reads them in `replay_matches` (bank.c:273) and `bank_snapshot` (bank.c:339) only after all joins (bank.c:324-327). The struct is 64 B, `_Alignas(64)` plus `_Static_assert` (accounts.h:64,69), and `xaligned_alloc` rounds the size up to a multiple of 64 (common.c), so the accounts do not falsely share cache lines. |
| `finished` | `done_m` | Incremented together with a broadcast under `done_m` (bank.c:179-182). Main (bank.c:312-320) and the auditor (bank.c:209-214) read it only under `done_m`, inside `while` loops. |
| `w[t].ok/rejected/record`, `aud.snapshots/bad_snapshots` | thread-private, then join | Written only by the owning thread. Main reads them after `pthread_join`, which gives happens-before (bank.c:324-344). In the hot loop the counters are locals (bank.c:164, 176-177). |
| `cfg`, `n` | read-only | Set before `pthread_create`. |

**I1 (sum) and I2 (≥ 0):** in `bank_transfer` (accounts.c:49-62) the check `src->balance >= amount`, the debit and the credit all run while *both* account mutexes are held. Any other thread that touches `src` or `dst` needs one of those mutexes, so it cannot see the state between check and debit (which protects I2) or between debit and credit (which protects I1). Transfers on disjoint accounts touch disjoint memory. `lowest` is updated after the debit under `src`'s lock (accounts.c:56-57). Only a debit can lower a balance, so `min(lowest) >= 0` checks I2 at **every** instant, not only in the final state. The M5 mutant shows this matters.

**Unlock on every path:** `bank_transfer` has a single exit after the two unlocks (accounts.c:61-63). Both the "done" and the "rejected" paths go through it, and there is no early `return`. The only other exits are `_exit` calls (invalid arguments at accounts.c:34-37, CHECK_PT failure), which end the process. `bank_snapshot` unlocks all n locks (accounts.c:80-81). `report_deadlock` unlocks right after a successful trylock (bank.c:233-234). Main checks the end state: `bank_destroy` (accounts.c:22-30) aborts on EBUSY, and Linux returns EBUSY for a locked default mutex. The M2 mutant was caught (see below).

**from == to:** this case cannot occur. `draw_proposal` builds `to = (from + 1 + r) % A` with `r ∈ [0, A-2]` (bank.c:98), so `to ≠ from` by construction (A ≥ 2 is enforced at bank.c:426). `bank_transfer` additionally rejects it as a precondition violation with `_exit(1)` (accounts.c:34-37), so the same mutex is never locked twice. The `make test` dump check found 0 out-of-range proposals in 3000.

### Formal no-circular-wait argument (LOCK_ORDERED)
The process has these mutexes: `acc[0..n-1].m`, `done_m` and `gate.m`, plus the A1/A2 start-gate internals. Give `acc[i].m` the rank i.

1. **Leaf locks:** `done_m` and `gate.m` are never held while another mutex is acquired, and they are never acquired while an account lock is held. Workers take `done_m` after their last transfer (bank.c:179), the auditor after `bank_snapshot` has released everything (bank.c:209), and main with no account lock held (bank.c:312). `pthread_cond_(timed)wait` releases `done_m` while it waits. So a thread blocked on a leaf lock holds no other lock, and a thread holding a leaf lock never blocks on a mutex. Leaf locks therefore cannot be part of a wait-for cycle.
2. **Account locks are only *blocking*-acquired in increasing rank:**
   - A transfer holds nothing and locks `min(from,to)`. Then, holding exactly that lock, it blocks only on `max(from,to)` (accounts.c:43-50, with `from ≠ to`, so the order is strict).
   - The snapshot holds `0..i-1` and blocks only on `i` (accounts.c:69-70).
   - The watchdog uses `pthread_mutex_trylock` (bank.c:232). Trylock never blocks, so it never creates a wait-for edge, and main holds at most one account lock at a time, briefly.

   So for every blocked thread t: **every lock t holds has a rank lower than the rank of the lock t waits for.**
3. **No cycle:** suppose there is a wait-for cycle t₁ → t₂ → … → t_k → t₁, where t_j waits for a lock L_j held by t_{j+1}. Each L_j is an account lock (by 1). t_{j+1} holds L_j and waits for L_{j+1}, so by 2, rank(L_j) < rank(L_{j+1}). Going round the cycle gives rank(L₁) < rank(L₂) < … < rank(L_k) < rank(L₁), which is a contradiction. Circular wait (Coffman condition 4) is impossible, so no deadlock, for any T and any number of auditors.
4. **Progress of the condition waits:** main and the auditor wait for `finished == T`. Every worker makes exactly X calls, and by 3 each call terminates. So every worker increments `finished` and broadcasts while holding `done_m`. There is no lost wake-up: the predicate is changed under the lock and the waiters re-check it in `while` loops. Broadcast is required because two different waiters (main and the auditor) wait on the same predicate. The M1 mutant confirms this.

**LOCK_NAIVE:** the lock order is from, then to. A 0→1 transfer holds 0 and waits for 1, while a 1→0 transfer holds 1 and waits for 0. All four Coffman conditions hold. The demo shows this: 4/4 runs deadlocked, and the gdb backtrace shows both threads in `bank_transfer` at accounts.c:50 with `(from=1,to=0)` and `(from=0,to=1)`. With naive order and T=1, deadlock is impossible: a single thread with `from ≠ to` never waits for itself. That is why naive T=1 is safe in `make test` and in the sanitizer suite.

### Consistent snapshot
The auditor holds all n locks at once (two-phase: acquire all locks, then release all; accounts.c:69-81). A transfer is "half done" only inside its critical section, and that requires holding two of these locks. So while the auditor holds all of them, no transfer is half done, and the values it reads are the state at one instant (the point where the auditor took the last lock). I1 and I2 must hold exactly in that state. The `make test` run "8 threads, A=16, audit-us 0" took 455 snapshots, all consistent.

### Other checklist points
- **RNG / proposals:** each thread has its own xorshift state, seeded by `rng_seed_for_thread(seed, tid)` (bank.c:163). `draw_proposal` makes exactly 3 draws per call and never reads balances or outcomes (bank.c:93-101). The loop runs exactly X times (bank.c:167). **The `--dump-proposals` claim is correct:** the list depends only on (seed, tid, A, M) (bank.c:96-99). `make test` shows equal md5 sums for T=1/T=8, B=1000/B=0 and ordered/naive, and different sums for another seed or another tid. Mutant M6 (one extra draw after a rejection) is caught by this test, and the T=1 replay also reports `MISMATCH`.
- **T=1 replay:** sequential semantics identical to `bank_transfer`, using the same `draw_proposal` (bank.c:256-276). 200 varied runs: 0 mismatches.
- **Watchdog:** `pthread_cond_timedwait` and `pthread_mutex_trylock` are `pthread_cond_*` / `pthread_mutex_*` calls, so they are **within the allowed API**. `pthread_condattr_setclock` is avoided on purpose. The watchdog only *detects*. It never changes the program's ordering: if the timeout fires after all workers finished, `finished == T` is re-read under the lock (bank.c:319) and the run goes on normally. Its `_exit` without cleanup (bank.c:243) is the documented exception (blocked threads cannot be joined).
- **Auditor pacing:** the timeout only sets the snapshot period. The absolute deadline is re-used across spurious wake-ups (bank.c:208-212). With `audit-us 0`, snapshots run back to back.
- **Timed region** (bank.c:306-330): it excludes thread creation, `bank_init`, the pre-faulting of `record`, verification and I/O. It includes the joins and, with `--audit`, the auditor (documented, `audit=1` column). Output is printed after the region and flushed for each rep.
- **CSV:** bank prints `bank,ordered|naive,T,A,X,b=B;m=M;audit=0|1,rep,wall,cpu,ok` (bank.c:559-561), and buffer prints `buffer,cond,P+K,C,p=P;k=K,m=M;j=J,rep,wall,cpu,ok` (buffer.c:584-586). Both match PLAN §5 exactly (10 columns). `make test` checks this with "bank CSV columns".
- **Compliance:** `grep` finds none of `pthread_barrier|spin|rwlock|sem_|omp|<thread>|atomic|futex|volatile|sched_yield|pthread_condattr` in the A3 sources. The only `nanosleep` is in common.c `simulate_work_ns`, which A3 does not use. Every pthread and alloc call goes through `CHECK_PT`, `xmalloc`, `xcalloc` or `xaligned_alloc`, or is checked explicitly (bank.c:149-154, 232-240). All threads are joined, and all mutexes and condition variables are destroyed (bank.c:357-361). memcheck: `in use at exit: 0 bytes`.
- **Deadlock demo kept out of `make test`:** confirmed. `run_tests.sh` and `run_sanitizers.sh` run naive only with T=1 (deadlock impossible, see above). `deadlock_demo.sh` bounds every process with `timeout $HARD` (watchdog + 30 s) and also bounds gdb, so it cannot hang. It left no processes behind.

## Tool results (command → result, short)
- `make clean && make` → 0 warnings (`-Werror`); `make debug tsan` → 0 warnings.
- `make test` → `== summary: 137 passed, 0 failed ==` (11.9 s). The coder's claim is verified.
- `bash tests/run_sanitizers.sh all` → `59 passed, 0 failed` once (claim verified). **But** the Helgrind bank audit run is flaky (F1): the suite's exact command fails 3 of 6 times; with the proposed suppression it fails 0 of 8.
- TSan (`setarch -R`, `halt_on_error=1 second_deadlock_stack=1`), 3 runs each, all `rc=0`, 0 warnings: T=16 A=3 tight; T=8 A=32 audit-us 0; T=4 A=2 audit reps=3; T=3 dump. Watchdog path (T=2, X=1e9, timeout 0.5 s): no TSan warning, report printed. The negative controls in the suite were detected: naive lock-order inversion (exit 66) and `bank_race_control` (exit 66). This confirms the tool works.
- Helgrind (T=3 A=4 tight audit-us 0) → `ERROR SUMMARY: 1 errors` = the F1 false positive (cond_timedwait internals, see stack in F1). Helgrind without `--audit` → 3/3 clean; `--audit-us 1000000` → 5/5 clean.
- DRD `--check-stack-var=yes` (same config) → `0 errors`; DRD dump run → `0 errors`.
- memcheck `--leak-check=full` (T=3 A=4 audit, reps 2) → `in use at exit: 0 bytes in 0 blocks`, `0 errors`.
- Helgrind on the watchdog path (`--transfers 1e9 --deadlock-timeout 1`) did not finish within 120 s (killed by `timeout`). Valgrind serializes threads and main did not get scheduled after its timed wait. This is a tool limitation, not part of the suite, and no action is needed.
- `RUNS=4 TIMEOUT_S=2 BT_LOG=… tests/deadlock_demo.sh` → naive 4/4 deadlocked and detected (2 of 2 accounts LOCKED), ordered control 4/4 OK, gdb bt: `bank_transfer (from=1, to=0 …) at src/accounts.c:50` and `(from=0, to=1 …) at src/accounts.c:50`. `3 passed, 0 failed`, 11.7 s.
- Clock check (python, 40 s): CLOCK_REALTIME − CLOCK_MONOTONIC stepped by −2.485 s (F3).

### Mutation tests (on a copy of the tree in the scratchpad; `src/` untouched)
| Mutant | How run | Result |
|--------|---------|--------|
| M1 `pthread_cond_signal` instead of broadcast (bank.c:181) | full `run_tests.sh` + targeted runs | **caught**: walls 32.5 s ≫ 0.5 s. In the suite this aborted with exit 124 (F2) instead of a FAIL line. |
| M2 missing unlock of `second` on the reject path | full `run_tests.sh` (stopped after the first 9 bank tests) | **caught**: 9/9 bank tests FAIL (`DEADLOCK suspected … 1 of 1 workers` for T=1, i.e. relock, and 2 of 2 for T=2) |
| M3 ordered mode uses from→to (swap removed) | T=8 A=2, watchdog 5 s | **caught**: DEADLOCK suspected, exit 1 |
| M4 auditor locks in reverse index order | T=8 A=2 audit-us 0, 3 runs | **caught** 3/3 (DEADLOCK suspected) |
| M5 balance check outside the locks | T=8 A=4 B=100 M=100 X=5e4, 10 seeds | **caught** 10/10 |
| M6 extra RNG draw after a rejected transfer | dump md5 B=1000 vs B=0; T=1 replay | **caught** (md5 differs; `replay=MISMATCH`) |

## Tests run (matrix + counts, loop iterations)
| Loop | Config | Iterations | Failures |
|------|--------|-----------|----------|
| Oversubscribed audit | T=4P=32, A=4, B=100, M=100, X=2000, audit-us 0, seeds 1..200 | 200 | 0 |
| Single CPU | `taskset -c 0`, T=8, A=2, B=50, M=60, X=2000, audit-us 0 | 200 | 0 |
| Mixed matrix | T=1..32, A=2..6, B=10, M=20, X=3000 | 300 | 0 |
| T=1 replay | A=2..8, B=0..49, M=1..90, X=5000 | 200 | 0 |
| Helgrind suite command | T=3 A=16 audit-us 0 | 6 (+8 with supp.) | 3 (0 with supp.) |
| TSan | 4 configs × 3 + watchdog | 13 | 0 |
| Deadlock demo | naive 4 + ordered 4 + gdb | 9 | 0 |

Total of the stress runs on the release binary: 1100 runs, 0 failures, every run bounded by `timeout` and a watchdog.

## Required for PASS (os-coder)
1. F1: add the Helgrind suppression (or another fix), use it only for the Helgrind runs, and document the false positive. `make sanitize` must pass reproducibly; I will re-run the Helgrind bank check ≥ 6 times.
2. Recommended in the same round (MINOR, cheap): F2 `|| true` in the 5 pipelines, and F4 wording.

## Coder response
| ID | Status | What was done |
|----|--------|---------------|
| F1 | fixed | New `tests/helgrind.supp` with exactly the suggested entry (`Helgrind:Misc`, `...`, `fun:pthread_cond_timedwait*`) plus a comment on why it is a glibc false positive. `tests/run_sanitizers.sh` passes it (`HG_SUPP`) only when the tool is `helgrind` (`valgrind_ok`, `valgrind_must_report`, `valgrind_must_report_bin` and the lock-order control). memcheck/DRD/TSan are unchanged. The negative controls run with the same file and still fire: helgrind counter race, `bb_race_control`, `bank_race_control` (Helgrind:Race), and naive lock order (Helgrind:LockOrder). The exact suite command `valgrind --tool=helgrind --error-exitcode=9 --suppressions=tests/helgrind.supp build/debug/bank --threads 3 --accounts 16 --transfers 300 --audit --audit-us 0` gave **8/8 runs rc=0, 0 errors**. With `-v`, `used_suppression: 1 glibc-cond-timedwait-timeout-internal-signal` appeared in 1 of 3 further runs, so the entry matches the real report. `run_sanitizers.sh all` → 59 passed, 0 failed. The false positive is recorded in PLAN `## Deviations` (M3 list). |
| F2 | fixed | `|| true` added inside the 5 command substitutions (walls, `dump()`, `bad`, `oks`, `reps`), so a failing `bank` gives a bad value and a FAIL line in the next check instead of stopping the suite. (A failing `dump` gives the md5 of empty input. The "dump prints X proposals" check (n_lines == 3000) still reports this as FAIL.) |
| F3 | no change | As agreed: documentation item for the report (watchdog = detection only, CLOCK_REALTIME can step). |
| F4 | fixed | bank.c:237 now prints `LOCKED at this instant`. `tests/deadlock_demo.sh:41` counted the old text and was updated to match; a demo run still shows "2 of 2 accounts locked". |
| F5 | no change | For os-experimenter (E3d: hit rate + watchdog S; time to deadlock ≤ S, not measured). |
| F6 | no change | Accepted by the reviewer. |

Verification: `make clean && make && make debug tsan` → 0 warnings; `make test` → 137 passed, 0 failed; `bash tests/run_sanitizers.sh all` → 59 passed, 0 failed; TSan (`setarch -R`) bank T=8 A=4 audit-us 0 and the watchdog path → 0 warnings; `RUNS=2 TIMEOUT_S=2 tests/deadlock_demo.sh` → 3 passed.
