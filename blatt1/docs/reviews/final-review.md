# Review final, Round 2 – 2026-12-06 – Verdict: PASS

Reviewed commit: 4ae9230 (blatt-PavelPustovoit). Scope: verify the fixes for F1–F5 (commits c433782, 4ae9230) and a
scope sanity check. Code and tests are unchanged since round 1 (`git diff --stat 43a6fe6..HEAD`: only report.md,
report.pdf, E4b_speedup.png, analyze.py, STATUS.md), so the suites were not re-run.

## Summary
All round-1 findings are fixed. Every new number in the report matches RUNLOG / bench.py DEVIATIONS / summaries.
The PDF has 5 pages with all fonts embedded. The plot is correct. The scope is clean. No BLOCKER and no MAJOR. Two NITs remain (R2-1, R2-2), both optional.

## Fix verification
| R1 ID | Status | Evidence |
|---|---|---|
| F1 MAJOR | fixed | report.md:36-37 (new "Messlauf" + "Parameter" rows). The new values match the sources. E1 mutex 10⁶ / T=1 10⁷ / local 2·10⁸ and E5a 10⁶ / T=1 10⁷ match RUNLOG:31-32 and bench.py:51. E4a cond 10⁷/2·10⁴/4000/2000 and spin 10⁷/10⁶/100 match RUNLOG:36-37 and bench.py:55-56,192-196. E5b 20 000 / 200 and T=16 200 / 50 match RUNLOG:41-43, bench.py:239-242 and summary/E5b.md (T=16 rows iters 200/50). R=10, seed 20261206 and timeout 60 s match RUNLOG:9-11. The rows also note that the comparison is per operation (ns/op), so the different N for mutex and local is explained. Identical workloads: report.md:44 "Spin/Mutex bzw. Spin/cond laufen immer mit identischer Arbeitslast" (RUNLOG:43-44, bench.py:64). |
| F2 MINOR | fixed | The glibc `pthread_barrier_wait` clause is gone. report.md:175-176 now attributes the cost to WSL2 futex wake-ups (RUNLOG:58). |
| F3 MINOR | fixed | `git show --stat c433782` touches only scripts/analyze.py (axhline moved after `vlines_cp`, with a comment) and results/plots/E4b_speedup.png. The PNG now has the x ticks 1, 2, 4, 8, 16 on log2, a correct C=4/P=8 marker and the S=1 line. The data matches summary/E4b (N=128 drops to about 2⁻⁶ at T=16; N=1024 stays at about 1). |
| F4 NIT | fixed | report.md:43-44 says "Q1–Q3 zu allen Medianen stehen in results/summary/". E5a T=8 now gives 72.4 [68.2–75.4] vs 66.1 [64.0–67.6] ns, which matches summary/E5a.md:11-12 (72.43 [68.19–75.35], 66.09 [63.96–67.64]). |
| F5 NIT | fixed | "ca. 0.1–0.4 ms" (report.md:250). This fits E4a (81.4 µs at T=4, 191 µs at T=8) and the grid estimate (≈0.22 ms at T=4). |

## New findings (round 2)
| ID | Severity | file:line | Problem | Suggested fix |
|----|----------|-----------|---------|---------------|
| R2-1 | NIT | report/report.md:135-136 | The A3 F3 remark was removed: the watchdog uses `pthread_cond_timedwait` with a CLOCK_REALTIME deadline (src/bank.c:128-134), and on WSL2 that clock was measured to step by −2.485 s. The sheet does not require it: it asks to *show* the deadlock and to justify the strategy, and both are still covered. The report still says "er erkennt nur und synchronisiert nichts", which is the part that matters for correctness. Only the agreement from the A3 review is lost. Not blocking. | Optional: add half a sentence back if space allows, e.g. "(Frist über CLOCK_REALTIME, kann sich unter WSL2 verschieben)". |
| R2-2 | NIT | report/report.md:37 | "bei T = 16 200 bzw. 50" can be misread as "T = 16 200". | Optional: "bei T = 16: 200 bzw. 50". |

## Tool results
- `pdfinfo report/report.pdf`: Pages 5, Title/Author set. The PDF (14:55:35) is newer than report.md (14:55:32), and both come from the same commit.
- `pdffonts`: 5 fonts (NimbusRoman Regular/BoldItalic, DejaVuSansMono Regular/Bold, LatinModernMath), all emb=yes sub=yes uni=yes.
- `pdftotext`: 0 replacement or tofu glyphs (U+FFFD/U+25A1). Superscripts (10⁶, 10⁷), ≤, · and – render. Page 1 is rendered at 60 dpi. The parameter table wraps inside the text width, with no overflow.
- `git status`: only `?? docs/reviews/final-review.md` (this file, not committed on purpose).
- `git diff --name-only origin/main...HEAD | grep -v '^blatt1/'`: 0 lines. Nothing outside blatt1/.

## Tests run
None (by instruction: code and tests are unchanged since round 1; round 1 results below still apply).

---

# Review final – 2026-12-06 – Verdict: FAIL (one documentation MAJOR, no code findings)

Reviewed commit: 43a6fe6 (blatt-PavelPustovoit), whole submission folder `blatt1/`. Per-task interleaving
analysis is not repeated here (A1–A5 reviews, all PASS). This round checks the clean-clone reproducibility, the
report (numbers, coverage of the sheet, technical correctness of the plain-style explanations), scope and the
repo-wide hard constraints.

## Summary
Code, build, tests and sanitizers reproduce from a clean clone (0 warnings, `make test` 236/236, `make tsan-test`
and `make sanitize` see tool table). All 40+ spot-checked report numbers match `results/`; scope is clean. One MAJOR: the
report does not state the measurement parameters (N, rounds, iterations, seed) that the sheet explicitly asks for.

## Findings
| ID | Severity | file:line | Problem | Suggested fix (owner) |
|----|----------|-----------|---------|-----------------------|
| F1 | MAJOR | report/report.md:36, 76-80, 173-176, 223-227, 229-244 | Sheet, "Abgabe und Bewertung": "Dokumentieren Sie Hardware, Betriebssystem, Compiler, Optimierung und **Messparameter**." The PDF reader never learns N per thread for E1 (mutex 10⁶, at T=1 10⁷; local 2·10⁸) or E5a (10⁶ / 10⁷), the rounds for E4a, the iterations for E5b (20 000 / 200 / 50, so the T=16 rows have a different workload than T≤8), or the seed (20261206). The only pointers are HTML `<!-- src: -->` comments, which are invisible in the PDF. E1 in particular compares mutex and local with **different N** (normalised to ns/op) without saying so; a grader could read that as an unfair comparison. | os-documenter: add one compact "Parameter" row to the table in §1 (or a 2-line paragraph), e.g. "E1: N/Thread mutex 10⁶ (T=1: 10⁷), local 2·10⁸, Vergleich je Operation; E4a: 2 000–10⁷ Runden; E4b: Iterationen so, dass ≈4·10⁸ Zellupdates; E5a: N = 10⁶ (T=1: 10⁷), gleich für spin/mutex; E5b: 20 000 Iter. (kurz) bzw. 200 (lang), bei T=16 200/50, cond und spin immer gleich; Seed 20261206; alle Details in results/RUNLOG.md". Also say once that cond/spin and spin/mutex pairs always share the same workload (sheet A5-C: "identische Arbeitslasten"). Keep ≤ 5 pages (e.g. shorten the E5b bullet list by a line). Rebuild the PDF. |
| F2 | MINOR | report/report.md:174-175 | "glibcs `pthread_barrier_wait` war genauso langsam (A4-Review)": the A4 review does not contain this. The only source is docs/PLAN.md:372-373 / tests/run_tests.sh:290 ("measured the same in a scratch program (not part of the submission)"). The measurement is not in `results/`, which breaks the rule "every number in the report comes from results/". | os-documenter: drop the clause and keep "es liegt an WSL2-Futex-Wakeups (RUNLOG)", or cite it honestly as "eine eigene Vorabmessung (nicht Teil der Abgabe)". |
| F3 | MINOR | results/plots/E4b_speedup.png, scripts/analyze.py:474,481 (vlines_cp at 198-203) | The plot is broken (all data squashed at the right edge, x tick "0" on a log axis). Cause: `ax.axhline(1, …)` (line 474) adds a Line2D with x data [0, 1] in axes coordinates; `vlines_cp` (line 199) collects the x data of *all* lines, so x = 0 and 1 become ticks on the log₂ axis. Only E4b calls `axhline` before `vlines_cp`. The PNG is a committed result artifact and is still referenced by results/RUNLOG.md:84, so a reader of `results/` finds a broken figure; it is not used in the report, so no grading impact on the report itself. | os-experimenter: fix, don't delete. Move `ax.axhline(1, color="0.6", lw=0.8)` below `vlines_cp(ax, p, c)` (or filter lines in `vlines_cp` to `ln.get_transform() == ax.transData`). Re-run `python3 scripts/analyze.py` (it is deterministic: in the clean clone it regenerated all summaries and plots byte-identically) and commit only the changed PNG + analyze.py. No re-measurement needed. |
| F4 | NIT | report/report.md:76-80, 223-227, 229-239 | Sheet asks for "Median und Streuung". E4b table and the two figures show IQR; E1/E5a text and the E5b table give medians only. | os-documenter, optional: the figures cover E1/E5b; add "[Q1–Q3] siehe results/summary" to the §1 method sentence. |
| F5 | NIT | report/report.md:249 | "eine cond-Barriere unter WSL2 0.2–0.4 ms" is taken from RUNLOG:112-113; for T=4 E4a measures 0.08 ms per crossing (0.2 ms is T=8). The grid-derived value (≈(1267−827)/2 µs ≈ 0.22 ms at T=4) supports the statement, so it is fine as an estimate. | optional: write "ca. 0.1–0.4 ms". |

No BLOCKER. No code findings.

## Correctness argument (spot check of the plain-language explanations against code and reviews)
- **Deadlock freedom (report:123-128).** "A blocked thread holds at most locks with smaller index and waits for a larger
  one; a wait-for cycle would need strictly increasing indices that return to the start" is the standard total-order
  argument and matches accounts.c (lock min index first, `from == to` excluded) and A3-review. The claim that
  `done_m`/gate are never held together with an account lock and the watchdog uses `trylock` matches A3-review. Correct.
- **Round separation (report:149-157).** The 3-thread trace (C last, resets count, increments generation, broadcasts,
  re-enters with my_gen = g+1; A/B wake on `generation != g`) matches barrier.c:39 (`while (b->generation == my_gen)`)
  and the A4-review trace. n = 1: last immediately, never waits. Correct.
- **Reset-before-publish (report:206-211).** spin_barrier.c:45 `store(count, 0, relaxed)` is sequenced before
  spin_barrier.c:48 `fetch_add(generation, 1, release)`; a waiter that sees the new generation (acquire, :54) also sees
  count = 0. The reversed-order failure (fast thread's arrival erased → everyone waits forever) matches A5-review:85-99
  (mutant hung 3/3). Correct.
- **Happens-before for the grid (report:213-217).** Arrival is `fetch_add(count, 1, acq_rel)` (:42): all arrivals form a
  release sequence, so the last arriver's acquire RMW synchronizes with every earlier arrival; its release increment of
  `generation` is read by each waiter's acquire load; transitivity gives visibility of all rows; the same chain in
  barrier 2 publishes thread 0's `cur` swap. Matches the code and A5-review:96-106. The "relaxed → TSan reports" claim
  matches A5-review:116 (3/3 each). Correct.
- **Spinlock (report:196-204)** matches spinlock.c:25-27 (exchange acquire, relaxed inner load, release store). Correct.
- **A2 (report:96-109):** `while` with spurious and stolen wake-up, signal suffices because the cond vars are homogeneous,
  broadcast on close — matches bounded_buffer.c:40,62 and A2-review:47-60. The cut formal invariant is not required by
  the sheet. Correct.
No claim in the report contradicts code or reviews.

## Coverage of the sheet's "Erläutern/Erklären/Begründen/Diskutieren" items
| Sheet item | Report |
|---|---|
| General: correctness independent of interleaving | §1, §2–6, §7 "Grenzen" |
| A1: data races, UB, influence of concurrent access; correct-looking race result not correct; race runtime no baseline | §2 (lines 59-71) |
| A1: compare the two correct variants at several T | §2 E1 |
| A2: wait predicates, re-check after wake-up, wake-up at close; put-after-close defined; C = 1; P/K combinations | §3 |
| A3: choose + justify deadlock-free strategy; show deadlock; consistent snapshot during transfers; per-thread RNG | §4 (snapshot alternatives cut, one valid method remains – sufficient: "wie … möglich wäre") |
| A4-A: round separation with fast re-entering threads; tests many short rounds, uneven speeds, n = 1 | §5 |
| A4-B: idle threads in both barriers; reference with tolerance; speed-up for sizes and T; influence of sync cost | §5 |
| A5-A: mutual exclusion and visibility | §6 |
| A5-B: justify memory order; why grid accesses and swap are visible after the barrier; volatile insufficient | §6 |
| A5-C: even/uneven work, short/long phases, T below/at/above P, wall + CPU time, P and C documented | §1, §6 E5a/E5b (E5a has no T = C; stated) |
| A5-C: discuss sync cost, coherence, imbalance, scheduling; spinning on a descheduled thread; many cores no guarantee | §6 |
| Abgabe: hardware, OS, compiler, optimisation | §1 |
| Abgabe: **measurement parameters** | **missing → F1** |
| Abgabe: median and spread; tools TSan/Helgrind/DRD; timing without race detector; test run ≠ proof | §1, §7 (spread partly, F4) |
The cuts named by the orchestrator (A3 snapshot alternatives, formal A2 invariant, E5b detail, E4a figure) removed
nothing the sheet explicitly requires.

## Report numbers (spot check, 45 values, all match)
E1 (summary/E1.md): 18.2, 84.2, 4.6×, 64.8, 85.5 ns; 0.380, 0.193, 0.0698, 0.0743 ns; 5.4×; 47.8× / 1150×; p 1.1e-5;
cpu/wall 7.49. Race (demos.md): 835 908 / 949 850 / 991 398, 47.5 %; 5 487 051 / 6 044 050 / 6 527 765, 75.6 %; 0/10.
E2: 36/36. E3: 635 538–637 601, 10 distinct; deadlock 10/10, ordered 10/10, 5 s. E4a: 24.9, 81.4, 191, 413 µs;
spin 112/206/430 ns; 4.2 ms (T=9), 8.3 ms (T=16), cond 0.22/0.41 ms. E4b table: all 6 rows × 5 columns; 69× (=1/0.0145);
S 0.963 / 1.02; −30 µs (−29.68). E5a: 7.15 vs 18.7, 72.4 vs 66.1 (1.10, p 0.0021, CPU 1.67), 155 vs 86.0 (1.80).
E5b table: all 8 rows; 26–44× (=1/0.0379, 1/0.0226); 10.7–15.7× / 22.7–84.4×; 0.947→1.03, 1.15→1.22; p 0.11.
env: i7-1185G7, P=8, C=4, 7.6 GiB (7 995 040 kB), Ubuntu 22.04.5, kernel 6.18.58.1, gcc 11.4.0, HZ=250, 520 rows.
Reviews: 236/236, 108/108, 59/59, 1 500 buffer and 1 100 bank stress runs, 20/20 per missing grid barrier, mutant 3/3.
Only unsourced claim: glibc `pthread_barrier_wait` comparison (F2).

## Tool results
| Command | Result |
|---|---|
| `git clone` → checkout blatt-PavelPustovoit (43a6fe6) → `cd blatt1 && make` | 0 warnings (`-Werror`), exit 0; nothing untracked needed |
| `make test` (clean clone) | `== summary: 236 passed, 0 failed ==`, 41 s |
| README example calls (13 program calls incl. `--help`, `--csv`, race demo) | all rc 0, outputs as documented (race: lost=276522 of 400000) |
| `RUNS=2 TIMEOUT_S=1 bash tests/deadlock_demo.sh` | 3 passed, 0 failed |
| `python3 scripts/bench.py --dry-run --mode minimal` | runs, prints plan and deviations |
| `python3 scripts/analyze.py` (clean clone) | rc 0; `git status` afterwards clean → summaries and plots regenerate byte-identically from results/raw |
| `make tsan-test` (clean clone) | `== summary: 59 passed, 0 failed ==`, exit 0 (race variant and *_race_control reported as intended, counted as PASS by the suite) |
| `make sanitize` (clean clone) | `== summary: 108 passed, 0 failed ==`, exit 0 (TSan + memcheck + helgrind + drd; negative controls reported by every tool) |
| Forbidden-API grep over src/ and tests/*.c | no hits |
| `stdatomic`/`atomic_` | only src/spinlock.{c,h}, src/spin_barrier.{c,h}, tests/spin_race_control.c (A5 negative control) |
| `nanosleep`/`usleep`/`sched_yield` | only common.c:132 `simulate_work_ns` (work simulation; `--jitter-us`) |
| `while` loops | cond-based or A5 atomics only; bank.c:210/313 and barrier_test.c:170 use `pthread_cond_(timed)wait` (watchdog/auditor period/injector period, detection/test only); buffer.c:359 is single-threaded selftest |
| CSV placement | every `printf` of a CSV line is after `/* timed region ends */` (counter.c:156/278, buffer.c:206, bank.c:330, barrier_test.c:240, grid.c:279) |
| `git diff --name-only origin/main...HEAD` outside blatt1/ | none (101 files, all in blatt1/) |
| tracked Zone.Identifier / build/ / scratch | none (`*:Zone.Identifier` and `build/` in blatt1/.gitignore; untracked Zone files in the work tree are ignored) |
| `pdfinfo report/report.pdf` | 5 pages; fonts all embedded; `pdftotext` has 0 U+FFFD; 2 figures (E1_throughput, E5b_bars) render; PDF text matches report.md (author, last edits) |

## Tests run
Clean clone: `make`, `make test` (236/236), 13 README calls, deadlock demo RUNS=2, `make tsan-test`, `make sanitize`,
analyze.py regeneration. No stress loops repeated (code unchanged since the A5 review, d2aaf0c → 43a6fe6 touched only
docs/, report/, results/, scripts/).
