---
description: Full pipeline – all milestones, experiments, documentation, final check
argument-hint: "[minimal|full]  (experiment mode, default minimal)"
---
Execute the whole plan in `docs/PLAN.md` §7 for OS Übungsblatt 1. Experiment mode: ${ARGUMENTS:-minimal}.

1. If `Makefile`/`src/` are missing, start with M1. For each of M1..M5 run the `/milestone` procedure
   (os-coder -> os-checker, at most 3 fix rounds). Skip milestones already marked `checked – PASS` in `docs/STATUS.md`.
   After each milestone, give me a one-line status.
2. When all five pass: launch `os-experimenter` with "Run docs/EXPERIMENTS.md in <mode> mode". Show me the
   dry-run estimate first and wait for my OK if it estimates more than 45 minutes.
3. Launch `os-documenter` with "Write README, report and presentation cheat sheet from the current results".
4. Launch `os-checker` with milestone `final`.
5. Finish with: the final verdict, open TODOs, the report page count, and the exact git commands for me to push and
   open the PR. **Do not push or open the PR yourself.**
