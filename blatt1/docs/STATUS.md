# Status board

| Milestone | Task | Coder | Checker | Notes |
|-----------|------|-------|---------|-------|
| M0 | Setup (fork, branch, tools) | – | – | |
| M1 | A1 counter (+ common, Makefile) | implemented (round 2: F1, F2, F4-F6 fixed) | checked – PASS (2026-12-05, round 2, ce343d6) | binaries in build/{release,debug,tsan}/; `make test` 27/27, `make sanitize` 17/17; open NITs R2-1..R2-3 only; see docs/reviews/A1-review.md |
| M2 | A2 bounded buffer | implemented (4f26ae8) | checked – PASS (2026-12-05, round 1, 4f26ae8) | `make test` 86/86, `run_sanitizers.sh all` 39/39 (verified); stress 1500 runs 0 fail; 8 mutants caught; open NITs F1-F5 only (CSV §5 wording, timed-region alloc negligible, ended_early check incomplete, selftest coverage, threads=P+K); see docs/reviews/A2-review.md |
| M3 | A3 bank transfers | implemented – awaiting os-checker (round 2: F1 helgrind suppression, F2, F4 fixed) | round 1 FAIL (2026-12-06, 71c9633) – re-check open | round 1: code correct, only MAJOR F1 (Helgrind glibc cond_timedwait false positive) -> tests/helgrind.supp, helgrind-only; 8/8 helgrind bank audit runs clean; `make test` 137/137, `run_sanitizers.sh all` 59/59; F3/F5/F6 no code change; see docs/reviews/A3-review.md |
| M4 | A4 barrier + grid | open | open | |
| M5 | A5 spinlock + spin barrier | open | open | |
| M6 | Experiments | – | – | |
| M7 | README + report | – | – | |
| M8 | Final check + PR (by you) | – | – | |

## Tools available (filled at M0)
gcc 11.4 · clang: no · TSan: yes (needs setarch -R) · valgrind: yes · python3/matplotlib 3.9: yes · pandoc/xelatex: yes · gdb: yes
