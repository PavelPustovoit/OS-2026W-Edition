# Betriebssysteme WS 2026/27 – Übungsblatt 1: Nebenläufigkeit mit POSIX Threads

C11-Lösung der Aufgaben 1–5 (gemeinsamer Zähler, Bounded Buffer, Kontotransfers, wiederverwendbare
Barriere + Jacobi-Gitter, Busy Waiting). Synchronisation ausschließlich mit `pthread_create/join`,
`pthread_mutex_*` und `pthread_cond_*`; C11-Atomics nur in Aufgabe 5 (`spinlock.*`, `spin_barrier.*`).
Der Bericht liegt in `report/report.md` bzw. `report/report.pdf`.

## Voraussetzungen

| Werkzeug | Zweck | Pflicht? |
|----------|-------|----------|
| Linux oder WSL2 (getestet: Ubuntu 22.04, Kernel 6.18 WSL2) | POSIX Threads | ja |
| `gcc` ≥ 9 (getestet: 11.4) oder `clang` (`make CC=clang`) | C11-Compiler | ja |
| `make`, `bash`, `coreutils` (`timeout`) | Build, Tests | ja |
| `python3` (≥ 3.8, nur Standardbibliothek) | `scripts/bench.py`, `scripts/analyze.py` | für Experimente |
| `matplotlib` | Plots in `analyze.py` (ohne: nur Tabellen) | optional |
| `valgrind` (memcheck, helgrind, drd) | `make sanitize` | optional |
| `gdb` | Backtrace in der Deadlock-Demo (`BT_LOG=…`) | optional |
| `pandoc` + `xelatex` | PDF des Berichts | optional |

`make check-tools` zeigt, was vorhanden ist. Auf WSL2-Kerneln mit hoher mmap-ASLR-Entropie bricht
ThreadSanitizer mit „unexpected memory mapping“ ab; Makefile und Skripte starten TSan-Binaries deshalb
mit `setarch $(uname -m) -R` (ASLR nur für diesen Prozess aus).

## Verzeichnisstruktur

```
Makefile
src/        common.{h,c}                      CHECK_PT, xmalloc, Uhren, Start-Gate, PRNG, Optionsparser
            counter.c                         A1 + A5-A (--variant race|mutex|local|spin)
            bounded_buffer.{h,c}, buffer.c    A2
            accounts.{h,c}, bank.c            A3
            barrier.{h,c}, barrier_test.c     A4-A (+ A5-B-Test mit --barrier spin)
            grid.c                            A4-B + A5-B (--barrier none|cond|spin)
            spinlock.{h,c}, spin_barrier.{h,c} A5 (C11-Atomics)
tests/      run_tests.sh                      funktionale Testmatrix (make test)
            run_sanitizers.sh, helgrind.supp  TSan / memcheck / helgrind / drd
            deadlock_demo.sh                  A3-Deadlock-Demo (nicht in make test)
            *_race_control.c                  Negativkontrollen für die Analysewerkzeuge
scripts/    env_info.sh, bench.py, analyze.py Umgebung, Messreihen, Auswertung
results/    env.txt, RUNLOG.md, raw/, summary/, plots/, logs/
report/     report.md, report.pdf
docs/       PLAN.md, EXPERIMENTS.md, STATUS.md, PRESENTATION.md, reviews/
```

## Bauen (`make`-Targets)

| Target | Wirkung | Ausgabe |
|--------|---------|---------|
| `make` | Release-Build `-std=c11 -O2 -Wall -Wextra -Wpedantic -Werror -pthread -D_POSIX_C_SOURCE=200809L` (nur diese Binaries werden gemessen) | `build/release/<prog>` |
| `make debug` | `-O0 -g` (valgrind, gdb) | `build/debug/<prog>` |
| `make tsan` | `-O1 -g -fsanitize=thread` (nie messen) | `build/tsan/<prog>` |
| `make test` | Release-Build + `tests/run_tests.sh` (ca. 2 min) | PASS/FAIL je Fall, Exit ≠ 0 bei Fehler |
| `make tsan-test` | TSan-Läufe aller Programme | |
| `make sanitize` | TSan + memcheck + helgrind + drd (ca. 6 min) | |
| `make deadlock-demo` | A3-Deadlock-Demo + geordnete Kontrolle | |
| `make check-tools` | listet verfügbare Werkzeuge | |
| `make clean` | löscht `build/` | |

`make clean && make EXTRA_CFLAGS=-DSPIN_SEQCST` baut Spinlock und Spin-Barriere mit
`memory_order_seq_cst` statt acquire/release (Vergleichsbasis).

## Programme

Alle Programme verstehen `--help`, `--threads T`, `--reps R` (R gemessene Wiederholungen, je eine
Ausgabezeile) und `--csv` (Benchmark-Modus: nur CSV-Zeilen
`prog,variant,threads,param1,param2,param3,rep,wall_s,cpu_s,ok`, ausgegeben nach dem gemessenen
Bereich). Exit-Code: 0 = alle Prüfungen bestanden, 1 = Prüfung fehlgeschlagen (bzw. Deadlock erkannt),
2 = Aufruffehler. Zeiten: `CLOCK_MONOTONIC` (wall) und `CLOCK_PROCESS_CPUTIME_ID` (CPU).

### A1 / A5-A: `counter`

```
build/release/counter --variant mutex --threads 4 --n 100000
```
* `--variant race|mutex|local|spin`: `race` = **absichtlicher Data Race** (Demo, meldet verlorene
  Updates, endet immer mit 0); `mutex` = Lock pro Inkrement; `local` = privat zählen, einmal unter dem
  Mutex addieren; `spin` = wie `mutex`, aber mit dem Spinlock aus A5.
* `--n N`: Inkremente pro Thread (Erwartung T·N). Ausgabe: `expected`, `actual`, `lost`, wall, cpu.

### A2: `buffer`

```
build/release/buffer --capacity 1 --producers 2 --consumers 3 --items 1000
build/release/buffer --selftest
```
* `--capacity C`, `--producers P`, `--consumers K`, `--items M` (IDs pro Produzent; Prüfung: jede ID genau
  einmal, FIFO je Produzent, `put` nach `close` → `BB_CLOSED`).
* `--threads T` = Kurzform für P = K = T; `--jitter-us J` = zufällige Arbeit 0..J µs pro Operation
  (nur Simulation), `--seed S` für deren PRNG.
* `--selftest`: deterministische Tests der close-Semantik.

### A3: `bank`

```
build/release/bank --accounts 16 --threads 4 --transfers 10000 --audit
build/release/bank --dump-proposals 0 --transfers 3 --threads 2
```
* `--accounts A`, `--initial B`, `--transfers X` (Vorschläge pro Thread, unabhängig vom Erfolg),
  `--max-amount M`, `--seed S` (Basis der Thread-PRNGs).
* `--lock-order ordered|naive`: `ordered` = kleinerer Index zuerst (deadlockfrei); `naive` = erst
  `from`, dann `to` (**kann verklemmen**, nur Demo).
* `--audit` (+ `--audit-us U`): Auditor-Thread nimmt während der Transfers konsistente Snapshots.
* `--deadlock-timeout S`: Watchdog, meldet nach S s „DEADLOCK suspected“ und endet mit 1
  (nur Erkennung; Default 0 = aus bei ordered, 5 s bei naive).
* `--dump-proposals TID`: druckt die Vorschlagsliste von Thread TID (Reproduzierbarkeit).

### A4-A / A5-B: `barrier_test`

```
build/release/barrier_test --barrier cond --threads 4 --rounds 2000 --jitter-us 5
build/release/barrier_test --barrier cond --threads 3 --rounds 500 --spurious-us 20
build/release/barrier_test --barrier spin --threads 4 --rounds 10000
```
* `--barrier cond|spin`, `--rounds R`, `--jitter-us J` (ungleiche Geschwindigkeiten).
* Prüft pro Runde `arrived == (r+1)·T` zwischen zwei Barrieren und genau einen SERIAL-Rückgabewert pro
  Runde. `--no-verify`: eine Barriere pro Runde, nur Zeitmessung (E4a).
* `--spurious-us U` (nur Test, nur `cond`): Hilfsthread broadcastet alle ~U µs auf die Bedingungsvariable
  der Barriere (simulierte Spurious Wakeups).

### A4-B / A5-B: `grid`

```
build/release/grid --barrier cond --threads 4 --size 128 --iters 100
build/release/grid --barrier spin --threads 4 --size 128 --iters 100 --imbalance 2 --csv
build/release/grid --barrier none --size 128 --iters 100
```
* `--barrier none|cond|spin` (`none` = sequentielle Referenz ohne Threads), `--size N` (N×N inkl. Rand),
  `--iters K`.
* `--imbalance F`: Thread 0 rechnet seinen Block F-mal (idempotent, erzeugt Lastungleichgewicht);
  `--work W`: zusätzliche Rechenarbeit pro Zeile (längere Phasen).
* `--tol X` (Default 1e-9): erlaubte Abweichung zur sequentiellen Referenz; `--no-verify` überspringt nur
  den Referenzlauf.

## Tests, Sanitizer, Deadlock-Demo

```
make test                                  # funktionale Matrix (C=1, viele P/K, n=1, Jitter, Überbelegung, ...)
make tsan-test                             # ThreadSanitizer
make sanitize                              # TSan + valgrind memcheck/helgrind/drd
make deadlock-demo                         # = bash tests/deadlock_demo.sh (RUNS=10, TIMEOUT_S=5)
RUNS=2 TIMEOUT_S=1 bash tests/deadlock_demo.sh
BT_LOG=results/logs/E3d_deadlock_bt.txt bash tests/deadlock_demo.sh   # zusätzlich gdb-Backtrace
```
* `make test` beendet sich mit Exit ≠ 0, wenn ein Fall fehlschlägt (Summenzeile
  `== summary: N passed, M failed ==`). `LONG=1 make test` nutzt 1e5 Barrierenrunden für jedes n.
* Der `race`-Zähler ist der einzige beabsichtigte Data Race: TSan **muss** ihn melden (Nachweis, dass
  das Werkzeug funktioniert). Weitere Negativkontrollen in `tests/*_race_control.c`.
* Helgrind/DRD modellieren keine C11-Atomics und laufen daher nicht auf den Spin-Pfaden (dort TSan);
  `tests/helgrind.supp` unterdrückt zwei glibc-interne Fehlmeldungen in `pthread_cond_(timed)wait`
  (Begründung im Bericht, Abschnitt 7).
* Die Deadlock-Demo verklemmt absichtlich (A=2, T=2, naive Reihenfolge); jeder Lauf ist durch Watchdog
  und `timeout` begrenzt.

## Experimente

```
bash scripts/env_info.sh                                       # -> results/env.txt (OUT=pfad für anderes Ziel)
python3 scripts/bench.py --dry-run --mode minimal              # Plan + geschätzte Dauer, misst nichts
python3 scripts/bench.py --mode minimal --reps 10              # Minimalmatrix (hier ~21 min)
python3 scripts/bench.py --mode full                           # volle Matrix (R=10 Default)
python3 scripts/bench.py --mode minimal --only E4a,E5a --out /tmp/res   # Teilmenge, anderes Zielverzeichnis
python3 scripts/analyze.py                                     # Tabellen + Plots aus results/raw
```
* `bench.py`: pro Konfiguration ein Korrektheits-Gate-Lauf, ein Warm-up, dann R gemessene Läufe, jeder
  als eigener Prozess mit `--csv --reps 1`; Reihenfolge randomisiert (`--seed`), gepaarte Varianten als
  Block; `--timeout` pro Prozess (Default 60 s). Fortsetzbar: vorhandene Zeilen werden übersprungen.
  Nur auf einer ruhigen Maschine und nie parallel zu `make test`/`make sanitize` laufen lassen
  (Spin-Messungen brechen unter Fremdlast ein).
* `analyze.py` (`--res DIR` für ein anderes Ergebnisverzeichnis): Median, Q1/Q3, Mann-Whitney-U für
  gepaarte Varianten; verwirft und meldet Zeilen mit `ok≠1`.

Ergebnisse:

| Pfad | Inhalt |
|------|--------|
| `results/env.txt` | Umgebung (CPU, P/C, Kernel, gcc, Flags, HZ) |
| `results/raw/E*.csv` | gemessene Zeilen; `E*_gate.csv` Gate + Warm-up |
| `results/summary/E*.md`, `.csv` | Tabellen (Median [Q1–Q3]); `demos.md` = Race-, Buffer-, Bank-, Deadlock-Demos |
| `results/plots/*.png` | Abbildungen für den Bericht |
| `results/logs/` | Reihenfolgen (Seed), Demo-Logs, gdb-Backtrace, Lastverlauf |
| `results/RUNLOG.md` | Protokoll, Abweichungen vom Versuchsplan, Befunde |

## Bericht bauen

```
pandoc report/report.md -o report/report.pdf --pdf-engine=xelatex \
       -V geometry:margin=2.2cm -V lang=de --resource-path=report
```
