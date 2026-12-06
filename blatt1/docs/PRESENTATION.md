# Spickzettel Vorstellung (5–10 min) – nicht Teil der Abgabe

Zahlen: `results/summary/*`, Begründungen: `report/report.md`, Details: `docs/reviews/A*-review.md`.

**A1 Zähler** (`counter.c`)
* Daten: `counter` (bzw. `racy_counter`). Invariante: `counter` = Summe der fertigen Inkremente → T·N nach den Joins.
* Entscheidung: Mutex um jedes `++` (RMW serialisiert, unlock hb nächstes lock); `local` zählt privat, addiert 1× unter dem Mutex.
* Zeigen: `race` verliert 47.5 % (T=2) bzw. 75.6 % (T=8) im Median; E1: mutex/local 47.8 (T=1) bis 1150 (T=16).
* Fragen: *Warum beweist ein richtiges `race`-Ergebnis nichts?* Data Race = UB (C11 §5.1.2.4), jedes Ergebnis erlaubt. *Warum `volatile`?* Nur gegen `-O2`-Falten, kein atomares RMW, keine Ordnung. *Warum ist `local` so schnell?* Kein gemeinsamer Zugriff im Loop; ns/op ist Untergrenze (ein Register-Add).

**A2 Bounded Buffer** (`bounded_buffer.c`)
* Daten: `buf, head, tail, count, closed` unter einem Mutex; `not_full` (nur Produzenten), `not_empty` (nur Konsumenten).
* Invariante: `0 ≤ count ≤ C`, Ring = FIFO, `closed` nur 0→1, nach close kein Einfügen.
* Entscheidung: `while (count==C && !closed)` / `while (count==0 && !closed)`; signal je Änderung; close = Broadcast auf beide.
* Zeigen: E2 36/36 Konfigurationen OK (C=1,2,16), jede ID genau einmal, put nach close → `BB_CLOSED`.
* Fragen: *Warum `while` statt `if`?* Spurious Wakeups + gestohlene Wakeups (anderer Konsument nimmt das Element vor dem Geweckten). *Warum reicht signal?* Homogene Wartende je Cond, 1 Element → 1 Konsument kann weiter. *Warum Broadcast bei close?* Prädikat ändert sich für alle Wartenden.

**A3 Bank** (`accounts.c`, `bank.c`)
* Daten: `acc[i].balance`, je ein Mutex. Invariante: Σ = A·B, nie < 0, ok+rejected = T·X.
* Entscheidung: beide Locks halten (Prüfen+Abbuchen+Gutschreiben atomar), immer kleinerer Index zuerst.
* Zeigen: naive Reihenfolge 10/10 Deadlocks (gdb: beide in `__lll_lock_wait`), geordnet 10/10 fertig.
* Fragen: *Warum deadlockfrei?* Jeder Blockierte wartet auf höheren Rang als alles Gehaltene → Zyklus hieße rank(L1)<…<rank(L1); „circular wait“ gebrochen. *Konsistenter Snapshot?* Auditor sperrt alle in derselben Reihenfolge. *Watchdog?* Nur Erkennung (cond_timedwait), keine Synchronisation.

**A4 Barriere + Gitter** (`barrier.c`, `grid.c`)
* Daten: `count`, `generation` unter Mutex; Gitter `u[0..1]`, `cur` (nur Thread 0 schreibt zwischen den Barrieren).
* Invariante: `count` = Ankünfte der Runde `generation`; Wartende verlassen nur bei `generation != my_gen`.
* Entscheidung: Letzter setzt `count=0`, `generation++`, Broadcast; Gitter: rechnen → B1 → swap → B2.
* Zeigen: E4b N=128 S=0.031 (T=8), N=1024 max S=1.20 – cond-Überquerung 25–413 µs auf WSL2.
* Fragen: *Warum zwei Barrieren?* B1: `dst` fertig vor Lesen + alte `cur`-Lesezugriffe vor dem Swap; B2: neues `cur` sichtbar, niemand schreibt in den Puffer, den ein Langsamer noch liest. *Schneller Thread kommt wieder?* zählt in frischer Runde, wartet auf neue Generation. *n=1?* wartet nie.

**A5 Busy Waiting** (`spinlock.c`, `spin_barrier.c`)
* Daten: `locked` (atomic_bool); `count`, `generation` (atomics, eigene Cache-Lines).
* Entscheidung: TTAS, Exchange acquire / Store release (synchronizes-with); Barriere: Reset von `count` *vor* `generation++` (release).
* Zeigen: E5b T≤P kurz: Spin 26–44× schneller; T=16: Spin 10.7–15.7× langsamer, Überquerung 4.2–8.3 ms.
* Fragen: *Was passiert, wenn ein Spinner auf einen verdrängten Teilnehmer wartet?* Er verbrennt seine ganze Zeitscheibe auf der CPU, die der Gesuchte bräuchte → ≈ 1 Zeitscheibe pro Überquerung. *Warum sind Gitterwerte nach der Barriere sichtbar?* sb → acq_rel-fetch_add → Letzter (acquire) → release `generation` → acquire-Load → sb, Transitivität. *Warum nicht `volatile`?* Keine Atomarität, keine happens-before-Kante, bleibt Data Race.
