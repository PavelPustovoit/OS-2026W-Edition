# Status board

| Milestone | Task | Coder | Checker | Notes |
|-----------|------|-------|---------|-------|
| M0 | Setup (fork, branch, tools) | – | – | |
| M1 | A1 counter (+ common, Makefile) | implemented (round 2: F1, F2, F4-F6 fixed) | checked – PASS (2026-12-05, round 2, ce343d6) | binaries in build/{release,debug,tsan}/; `make test` 27/27, `make sanitize` 17/17; open NITs R2-1..R2-3 only; see docs/reviews/A1-review.md |
| M2 | A2 bounded buffer | implemented (4f26ae8) | checked – PASS (2026-12-05, round 1, 4f26ae8) | `make test` 86/86, `run_sanitizers.sh all` 39/39 (verified); stress 1500 runs 0 fail; 8 mutants caught; open NITs F1-F5 only (CSV §5 wording, timed-region alloc negligible, ended_early check incomplete, selftest coverage, threads=P+K); see docs/reviews/A2-review.md |
| M3 | A3 bank transfers | implemented (round 2: F1 helgrind suppression, F2, F4 fixed; 06d7d52) | checked – PASS (2026-12-06, round 2, 06d7d52) | `make test` 137/137, `run_sanitizers.sh all` 59/59 ×2 (verified); helgrind bank audit 16/16 clean with supp. (1/4 FP without); suppression probe: Race/LockOrder/user-side Misc not hidden; M1 signal mutant now FAIL line + summary (no exit 124); deadlock demo 3/3; open NITs R2-1 (vacuous dump checks on failing bank), R2-2 (anchor supp. on `__pthread_cond_wait_common`), F3/F5 for report/experiments; see docs/reviews/A3-review.md |
| M4 | A4 barrier + grid | implemented (2689815) | checked – PASS (2026-12-06, round 1, 2689815) | `make test` 202/202, `run_sanitizers.sh all` 90/90 (verified); TSan 12 extra runs clean; stress 200 loop + 40 oversub (T=32) + 40 taskset -c 0, 0 fail; own mutants (if/no-reset/signal/count-predicate, grid w/o #1 or #2) all caught; helgrind supp. 2 verified narrow (probe still reported); open: MINOR F1 (`--spurious-us 0` makes injector poll -> use min 1 us), NITs F2 (NaN comment grid.c:304), F3, F4 (report wording); see docs/reviews/A4-review.md |
| M5 | A5 spinlock + spin barrier | implemented (f9ff064) | checked – PASS (2026-12-06, round 1, f9ff064) | `make test` 236/236, `run_sanitizers.sh all` 108/108 (verified; spin_race_control real clean, relaxed reported); own TSan 7 spin configs x3 clean; stress 200 bt + 200 grid, 40 oversub (T=32), 40 taskset -c 0, 0 fail (on idle machine; 5 timeouts while sanitizer suite ran concurrently -> F1: never benchmark spin under load); mutants publish-before-reset / late my_gen (hang), relaxed gen / relaxed count (TSan) all caught; A4 F1+F2 fixed; open NITs F1-F3 only; see docs/reviews/A5-review.md |
| M6 | Experiments | – | – | done (os-experimenter, 2026-12-06): minimal matrix, R=10, seed 20261206, 20.8 min; 520/520 timed rows ok=1, 0 timeouts, all gates pass; deviations (sizes for WSL2, A1 F7) + findings H1–H5/E1/E4 in results/RUNLOG.md; tables results/summary/, plots results/plots/ |
| M7 | README + report | – | – | |
| M8 | Final check + PR (by you) | – | – | |

## Tools available (filled at M0)
gcc 11.4 · clang: no · TSan: yes (needs setarch -R) · valgrind: yes · python3/matplotlib 3.9: yes · pandoc/xelatex: yes · gdb: yes
