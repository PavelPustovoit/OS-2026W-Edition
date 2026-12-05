---
description: Implement and verify one milestone (M1..M5) with the os-coder -> os-checker loop
argument-hint: <M1|M2|M3|M4|M5>
---
Run milestone **$ARGUMENTS** from `docs/PLAN.md` §7.

1. Launch the `os-coder` subagent with: "Implement milestone $ARGUMENTS as specified in docs/PLAN.md. Follow CLAUDE.md."
2. Launch the `os-checker` subagent for the matching task (M1=A1, M2=A2, M3=A3, M4=A4, M5=A5).
3. If the verdict is FAIL: launch `os-coder` again with "Fix all BLOCKER/MAJOR findings in docs/reviews/A<n>-review.md",
   then `os-checker` again. Stop after **3** rounds and ask me how to proceed.
4. When it passes, show me: the verdict, a 5-line summary of the synchronization design, and the
   2–3 lines of code I should be able to explain in the presentation.
