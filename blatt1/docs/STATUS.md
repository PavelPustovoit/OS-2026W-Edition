# Status board

| Milestone | Task | Coder | Checker | Notes |
|-----------|------|-------|---------|-------|
| M0 | Setup (fork, branch, tools) | – | – | |
| M1 | A1 counter (+ common, Makefile) | implemented (round 2: F1, F2, F4-F6 fixed) | checked – PASS (2026-12-05, round 2, ce343d6) | binaries in build/{release,debug,tsan}/; `make test` 27/27, `make sanitize` 17/17; open NITs R2-1..R2-3 only; see docs/reviews/A1-review.md |
| M2 | A2 bounded buffer | implemented – awaiting os-checker | open | `make test` 86/86, `make sanitize` 39/39; R2-1 (fflush per rep) fixed in counter too |
| M3 | A3 bank transfers | open | open | |
| M4 | A4 barrier + grid | open | open | |
| M5 | A5 spinlock + spin barrier | open | open | |
| M6 | Experiments | – | – | |
| M7 | README + report | – | – | |
| M8 | Final check + PR (by you) | – | – | |

## Tools available (filled at M0)
gcc 11.4 · clang: no · TSan: yes (needs setarch -R) · valgrind: yes · python3/matplotlib 3.9: yes · pandoc/xelatex: yes · gdb: yes
