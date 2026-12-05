# Start here – at work in VS Code

## 0. Requirements (once)
You need Linux, because of pthreads, valgrind and `lscpu`. On Windows, use **WSL2 + Ubuntu** and open
the folder with the VS Code "WSL" extension. On macOS everything works except valgrind (TSan is enough there).

```bash
sudo apt update && sudo apt install -y build-essential gdb valgrind python3-matplotlib pandoc texlive-xetex texlive-lang-german poppler-utils
```
(pandoc/texlive is only needed for the PDF report; it is big, so skip it if you have no time.)

## 1. Fork, clone, branch (M0)
1. On GitHub: fork `https://github.com/syssoft-os/OS-2026W-Edition`.
2. Run:
```bash
git clone git@github.com:<your-user>/OS-2026W-Edition.git && cd OS-2026W-Edition
git checkout -b blatt1-<your-user>
mkdir blatt1 && cp -r /path/to/os-blatt1/. blatt1/     # this kit (includes the hidden .claude folder!)
cd blatt1 && code .
```
3. In the VS Code terminal (inside `blatt1/`), start `claude`. It picks up `CLAUDE.md` and `.claude/agents|commands`
   from this folder. Check with `/agents`: you should see os-coder, os-checker, os-experimenter, os-documenter.

## 2. Run
- Everything in one go: `/pipeline minimal`. It pauses before long experiment runs.
- Step by step (recommended, so you understand each part): `/milestone M1` … `/milestone M5`,
  then `/experiments minimal` (or `full`), then ask: *"use os-documenter to write README, report and cheat sheet"*,
  then *"use os-checker with milestone final"*.
- Progress is tracked in `docs/STATUS.md`, reviews are in `docs/reviews/`, results in `results/`.

Tip: start the experiments, then read the code and `docs/reviews/*` while they run.

## 3. Submit (you do this yourself, by Sun 06.12.2026 24:00 MEZ)
```bash
cd ..   # repo root
git status            # only blatt1/ may have changed
git push -u origin blatt1-<your-user>
```
Then open a **pull request** on GitHub against `syssoft-os/OS-2026W-Edition`. Pushing to the fork alone does not count.
Before the PR, decide whether `blatt1/.claude/`, `CLAUDE.md`, `START_HERE.md` and `docs/` stay in the submission
(`git rm -r --cached` to drop them) and check the course's policy on AI tools.

## Files in this kit
| File | Purpose |
|------|---------|
| `docs/PLAN.md` | task analysis, architecture, CLI/CSV contracts, design + correctness arguments per task, schedule |
| `docs/EXPERIMENTS.md` | design of experiments E1–E5 (factors, levels, responses, hypotheses, minimal/full matrix) |
| `CLAUDE.md` | hard rules from the sheet, shared by all agents |
| `.claude/agents/os-coder.md` | implementation agent |
| `.claude/agents/os-checker.md` | review + TSan/Helgrind/DRD/stress agent (never edits code) |
| `.claude/agents/os-experimenter.md` | benchmark driver, statistics, plots |
| `.claude/agents/os-documenter.md` | README, German report, presentation cheat sheet |
| `.claude/commands/*.md` | `/milestone`, `/pipeline`, `/experiments` orchestration |
| `docs/STATUS.md` | status board the agents update |
