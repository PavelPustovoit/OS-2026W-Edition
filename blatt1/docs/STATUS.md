# Status board

| Milestone | Task | Coder | Checker | Notes |
|-----------|------|-------|---------|-------|
| M0 | Setup (fork, branch, tools) | – | – | |
| M1 | A1 counter (+ common, Makefile) | implemented – awaiting os-checker | open | binaries in build/{release,debug,tsan}/; `make test`, `make tsan-test`, `make sanitize` |
| M2 | A2 bounded buffer | open | open | |
| M3 | A3 bank transfers | open | open | |
| M4 | A4 barrier + grid | open | open | |
| M5 | A5 spinlock + spin barrier | open | open | |
| M6 | Experiments | – | – | |
| M7 | README + report | – | – | |
| M8 | Final check + PR (by you) | – | – | |

## Tools available (filled at M0)
gcc 11.4 · clang: no · TSan: yes (needs setarch -R) · valgrind: yes · python3/matplotlib 3.9: yes · pandoc/xelatex: yes · gdb: yes
