---
title: "Betriebssysteme WS 2026/27 – Übungsblatt 1: Nebenläufigkeit mit POSIX Threads"
author: "<Name>"
date: "06.12.2026"
lang: de
fontsize: 10pt
mainfont: "Nimbus Roman"
monofont: "DejaVu Sans Mono"
header-includes:
  - \usepackage{float}
  - \floatplacement{figure}{htbp}
  - \renewcommand{\topfraction}{0.9}
  - \renewcommand{\textfraction}{0.07}
  - \renewcommand{\floatpagefraction}{0.85}
  - \setlength{\parskip}{0.25em}
  - \usepackage{titling}
  - \setlength{\droptitle}{-3em}
  - \usepackage{titlesec}
  - \titlespacing*{\section}{0pt}{1.4ex plus 0.5ex}{0.6ex}
---

# 1 Einleitung und Umgebung

C11, Synchronisation nur über `pthread_mutex_*`/`pthread_cond_*`, Atomics und Busy Waiting nur in Aufgabe 5.
Jedes Programm prüft sein Ergebnis selbst (Exit 0/1/2). Je Aufgabe werden *gemeinsame Daten, Invariante und
Synchronisationsentscheidung* begründet; die Messungen ergänzen das Argument, sie ersetzen es nicht.

<!-- src: results/env.txt, results/RUNLOG.md -->
| Merkmal | Wert |
|---|---|
| CPU | Intel i7-1185G7, C = 4 Kerne, SMT → P = 8 logische CPUs, L3 12 MiB, Line 64 B |
| System | WSL2, Ubuntu 22.04.5, Kernel 6.18.58.1 (WSL2), 7.6 GiB |
| Compiler | gcc 11.4.0, `-std=c11 -O2 -Wall -Wextra -Wpedantic -Werror -pthread` |
| CPU-Zeit | tick-basiert, `HZ=250` (ungenau unter ≈100 ms) |
| Messlauf | Minimalmatrix, R = 10, Seed 20261206; 520 Zeilen, alle `ok=1`, 0 Timeouts |

**Messmethode.** Wall-Zeit `CLOCK_MONOTONIC`, CPU-Zeit `CLOCK_PROCESS_CPUTIME_ID`, gemessen vom Öffnen eines
Start-Gates bis zum letzten `pthread_join` (Erzeugung, Verifikation, Ausgabe außerhalb). Je Konfiguration:
Korrektheits-Gate, Warm-up, dann R = 10 Läufe als eigene Prozesse in randomisierter Reihenfolge. Angegeben: Median
[Q1–Q3], exakter Mann-Whitney-U-Test (kleinstmögliches p bei 10 gegen 10: $1.1\cdot 10^{-5}$). Nur
Release-Binaries, kein Race-Detektor. Größen sind an die Maschine angepasst (RUNLOG), verglichen wird normiert.
**Einschränkung:** unter WSL2 laufen Futex-Wakeups über den Hypervisor; absolute Kosten blockierender
Synchronisation sind nicht auf Bare Metal übertragbar. Die Last (bis 9.6) stammt von den gemessenen Spin-Threads;
Fremdlast ist damit nicht ausgeschlossen. <!-- src: results/RUNLOG.md -->

# 2 Aufgabe 1 – Gemeinsamer Zähler

**Daten:** `counter`. **Invariante:** `counter` = Summe aller abgeschlossenen Inkremente, nach den Joins T·N.
**Entscheidung:** `mutex` sperrt um jedes `counter++`; die Read-Modify-Write-Folgen sind serialisiert, und jedes
`unlock` *happens-before* dem nächsten `lock`. `local` zählt privat und addiert einmal unter dem Mutex;
`pthread_join` liefert die Happens-before-Kante zu `main`.

**Data Race und UB.** `race` greift unsynchronisiert und schreibend auf ein nicht-atomares Objekt zu: nach C11
§5.1.2.4 ein Data Race, also *undefiniertes Verhalten* – jedes Ergebnis ist erlaubt, auch das richtige; ein korrekt
aussehender Wert beweist nichts. Der Compiler darf unter der Annahme „kein Race“ Loads hochziehen und Stores
zusammenfassen (bei `-O2` etwa zu `+= N`), was die Verluste verdecken würde; deshalb ist der Demo-Zähler
`volatile`, was `++` aber weder atomar noch geordnet macht.

<!-- src: results/summary/demos.md -->
| T | Läufe | erwartet | verloren min / Median / max | Median-Anteil | zufällig korrekt |
|---|---|---|---|---|---|
| 2 | 10 | 2 000 000 | 835 908 / 949 850 / 991 398 | 47.5 % | 0/10 |
| 8 | 10 | 8 000 000 | 5 487 051 / 6 044 050 / 6 527 765 | 75.6 % | 0/10 |

Die `race`-Zeit ist **keine Vergleichsbasis**: sie misst ein UB-Programm, das weniger Arbeit tut als verlangt.

![E1: Durchsatz mutex vs. local (Median, IQR; n=10, R=10)](../results/plots/E1_throughput.png){width=42%}
<!-- src: results/summary/E1.md, results/plots/E1_throughput.png -->

**E1.** `mutex`: 18.2 ns/op bei T = 1, 84.2 bei T = 2 (×4.6), 64.8 bei T = 8, 85.5 bei T = 16 – der Durchsatz
stagniert bei ≈10⁷ op/s. `local`: 0.380 → 0.193 → 0.0698 ns/op für T = 1, 2, 8 (5.4-facher Durchsatz bei T = 8,
unterlinear wegen SMT), flach bei T = 16 (0.0743). mutex/local wächst von 47.8 auf 1150 (p = $1.1\cdot 10^{-5}$ bei jedem
T). *Deutung:* unter Konkurrenz wandert die Cache-Line des Mutex-Worts bei jedem Inkrement zwischen den Kernen
(Ping-Pong; `counter` liegt auf einer zweiten Line), Verlierer schlafen per Futex und müssen geweckt werden – CPU
ohne Fortschritt (cpu/wall 4.86 bei T = 8, 7.49 bei T = 16). `local` teilt im Hot Loop nichts und skaliert bis P.
Die `local`-Schleife hält nur eine leere `asm`-Optimierungsbarriere
am Leben; ihr ns/op ist eine *Untergrenze* (ein Register-Add), nicht „dieselbe Arbeit ohne Lock“. <!-- src: docs/reviews/A1-review.md -->

# 3 Aufgabe 2 – Bounded Buffer

**Zustand** unter einem Mutex `m`: Ring `buf[C]`, `head`, `tail`, `count`, `closed`; Bedingungsvariablen
`not_full` (nur Produzenten warten) und `not_empty` (nur Konsumenten). **Invarianten** bei freiem `m`:
`0 ≤ count ≤ C`; Elemente = `buf[head … head+count−1 mod C]`, ältestes zuerst; `closed` nur 0 → 1; nach `close`
kein Einfügen mehr.

**Prädikate.** `put`: `while (count == C && !closed) wait(not_full)`; `get`: `while (count == 0 && !closed)
wait(not_empty)`; geprüft immer unter `m`. `while` statt `if`, weil (a) *Spurious Wakeups* erlaubt sind und
(b) Wakeups *gestohlen* werden: zwischen Signal und Wiedererlangen von `m` kann ein neu ankommender Konsument das
Element nehmen. **Ein Signal je Zustandsänderung genügt:** jede Bedingungsvariable hat nur eine Sorte Wartender,
und ein `put` schafft genau ein Element, also kann genau ein Konsument weiter (symmetrisch für freie Plätze). Das
Review beweist mit `min(count, W+S) ≤ S` (W blockierte, S geweckte, noch nicht laufende Konsumenten), dass nie ein
Element neben einem schlafenden Konsumenten liegen bleibt. <!-- src: docs/reviews/A2-review.md -->

**Close.** `main` joint die Produzenten, dann `bb_close`: `closed = true` und **Broadcast auf beide**
Bedingungsvariablen, denn das Prädikat ändert sich für *alle* Wartenden. Konsumenten leeren den Rest (`get`
liefert, solange `count > 0`) und erhalten erst bei `count == 0 && closed` `BB_CLOSED`; da nichts mehr nachkommt,
terminieren alle. `put` nach `close` speichert nichts und liefert `BB_CLOSED` (der Aufrufer behält das Element),
auch für einen auf vollem Puffer blockierten Produzenten.

**Genau einmal.** IDs `p·M + i`; Konsumenten protokollieren privat, `main` zählt nach den Joins jede ID in
`seen[P·M]` (jede genau 1, Summe P·M). Zusätzlich FIFO je Produzent in jeder Konsumentenfolge, kein Ende vor
`close`, `put`/`get` nach `close` → `BB_CLOSED`, `--selftest` der Close-Fälle. Testmatrix E2 (M = 10⁴): C ∈ {1, 2,
16} × (P, K) ∈ {(1,1), (1,4), (4,1), (4,4), (8,2), (2,8)} × Jitter ∈ {0, 50 µs} = **36/36 OK**, jeweils 0 fehlend,
0 doppelt, 0 FIFO-Verletzungen, `put` nach `close` = `BB_CLOSED`. <!-- src: results/summary/demos.md -->

# 4 Aufgabe 3 – Kontotransfers

**Daten:** `acc[i].balance` mit eigenem Mutex `acc[i].m` (je eine Cache-Line). **Invarianten:** Σ = A·B; kein Stand
< 0 zu *keinem* Zeitpunkt (Tiefstwert wird mitgeführt); ok + rejected = T·X. **Transfer:** beide Mutexe halten,
dann Prüfung `balance ≥ amount`, Abbuchung, Gutschrift – kein anderer Thread kann den Zwischenzustand sehen, da
er dafür einen der Locks bräuchte.

**Geordnetes Sperren.** Immer `min(from, to)` zuerst; Rang von `acc[i].m` = i. Ein blockierter Transfer hält den
kleineren und wartet auf den größeren Lock; der Snapshot hält 0…i−1 und wartet auf i; `done_m`/Gate sind
Blatt-Locks, der Watchdog nutzt nur `trylock`. Also hat jeder gehaltene Lock eines blockierten Threads kleineren
Rang als der erwartete. Ein Zyklus $t_1 \to \dots \to t_1$ im Wait-for-Graphen ($t_j$ wartet auf $L_j$, den $t_{j+1}$ hält) ergäbe
$\mathrm{rank}(L_1) < \mathrm{rank}(L_2) < \dots < \mathrm{rank}(L_1)$ – Widerspruch: die Coffman-Bedingung *zirkuläres Warten* ist gebrochen.
<!-- src: docs/reviews/A3-review.md -->

**Naiv** (`from`, dann `to`): `T1(0→1): lock(0)` · `T2(1→0): lock(1)` · `T1: lock(1)` blockiert · `T2: lock(0)`
blockiert. Demo (A = 2, T = 2, X = 10⁶): **10/10** verklemmt, erkannt vom Watchdog nach S = 5 s; geordnete
Kontrolle 10/10 fertig; gdb zeigt beide Worker in `bank_transfer` (0→1 bzw. 1→0) in `__lll_lock_wait`. Die Zeit
bis zum Deadlock ist **nicht** gemessen, nur ≤ S. Der Watchdog (`pthread_cond_timedwait`, `CLOCK_REALTIME`) ist
reine *Erkennung*; `CLOCK_REALTIME` kann unter WSL2 springen (Review: 2.485 s zurück binnen 15 s), was Erkennung
verzögern oder fälschlich auslösen, aber die Korrektheit nicht berühren kann.
<!-- src: results/summary/demos.md, results/logs/E3d_deadlock_bt.txt, docs/reviews/A3-review.md -->

**Konsistenter Snapshot.** Der Auditor sperrt *alle* Konten in derselben globalen Reihenfolge (deadlockfrei),
summiert, gibt frei. Ein halber Transfer existiert nur in einem kritischen Abschnitt mit zwei dieser Locks; hält
der Auditor alle, sieht er den Zustand eines Zeitpunkts. Alternativen: Reader-Writer-Schema aus Mutex + Cond oder
Versionszähler mit Wiederholung.

**RNG.** Eigener xorshift64\*-Zustand je Thread, Seed = `base ^ (0x9E3779B97F4A7C15·(tid+1))`; genau drei
Ziehungen je Vorschlag (`to ≠ from` ohne Schleife), unabhängig vom Ergebnis. Die Liste von Thread 0 ist bei T = 8
und T = 2 bitgleich (SHA-256), bei Seed 2 verschieden. Bei identischen Vorschlägen schwankt die Erfolgszahl
(T = 8: 635 538 / 637 050 / 637 601, 10 verschiedene Werte in 10 Läufen) nur durch die Verzahnung; alle
Invarianten halten 10/10. <!-- src: results/summary/demos.md -->

# 5 Aufgabe 4 – Barriere und Jacobi-Gitter

**Barriere** (`count`, `generation` unter `m`): `my_gen = generation`; der n-te setzt `count = 0`, erhöht
`generation`, broadcastet (alle n−1 müssen weiter) und erhält `SERIAL`; die anderen warten in
`while (generation == my_gen)`. **Rundentrennung** (n = 3): A, B warten in Runde g. C kommt zuletzt: `count = 0`,
`generation = g+1`, Broadcast, Unlock – und betritt sofort Runde g+1 (`my_gen = g+1`, `count = 1`, wartet). A
erhält `m`, sieht `g+1 ≠ g`, geht; ebenso B; beide zählen in g+1 auf 3, B öffnet. C kann g+1 nicht allein beenden,
denn A und B müssten dort erst ankommen; da `count` vor dem Unlock zurückgesetzt wurde, zählt C in der frischen
Runde. Ein Prädikat über `count` statt `generation` verklemmt hier. **n = 1:** `++count == n`, nie Warten.
<!-- src: docs/reviews/A4-review.md -->

**Tests.** `barrier_test` erhöht je Runde `arrived`, wartet, prüft **`arrived == (r+1)·T`**, wartet erneut – exakt,
denn niemand verlässt Barriere 1, bevor alle erhöht haben (≥), und Erhöhungen für r+1 folgen erst nach Barriere 2,
die alle Prüfungen abwartet (≤). Dazu SERIAL-Summe = Rundenzahl, n = 1 mit 10⁵ Runden, Jitter, Überbelegung.
`--spurious-us` (Hilfsthread broadcastet periodisch) testet die *Wiederholungsprüfung* (`if`-Mutant fällt nur so
auf), nicht, ob jeder Wartende geweckt wird (ein `signal`-Mutant fällt nur ohne Injektor durch Hängen auf).

**Gitter.** Puffer `u[0]`, `u[1]`, Index `cur` (nur Thread 0 schreibt); Zeilenblöcke `lo = 1 + t(N−2)/T`. Threads
mit leerem Block rufen trotzdem beide Barrieren. Iteration: eigene Zeilen `src → dst` → **B1** → Thread 0:
`cur = 1−cur` → **B2**. *B1:* `dst` ist komplett, bevor es jemand als `src` liest (Halo-Zeilen vom Nachbarn), und
alle Lesezugriffe auf das alte `cur` liegen vor dem Schreiben. *B2:* das neue `cur` happens-before jedem Lesen in
der nächsten Iteration, und kein schneller Thread schreibt in den Puffer, den ein langsamer noch liest. Ohne B1
bzw. B2 scheiterten je 20/20 Läufe; ohne B2 melden TSan, Helgrind und DRD den Race. Prüfung: max |u − Referenz| ≤
$10^{-9}$ gegen einen sequentiellen Lauf (gemessen stets 0), Ränder unverändert, Werte in [0, 1].

**Synchronisationskosten.** <!-- src: results/summary/E4a.md --> Eine cond-Überquerung kostet 24.9 µs (T = 2), 81.4 (T = 4), 191 (T = 8), 413 µs
(T = 16); glibcs `pthread_barrier_wait` war hier ebenso langsam (A4-Review) – Ursache sind WSL2-Futex-Wakeups. Je
Gitter-Iteration fallen zwei Überquerungen an (Rechnen/Sync in µs/Iteration geschätzt):

<!-- src: results/summary/E4b.md -->
| N (iters) | T | S [Q1–Q3] | µs/Iter | Rechnen | Sync |
|---|---|---|---|---|---|
| 128 (25 195) | 2 | 0.213 [0.212–0.214] | 57.3 | 6.1 | 51.2 |
| 128 | 8 | 0.0310 [0.0309–0.0312] | 394.7 | 1.5 | 393.2 |
| 128 | 16 | 0.0145 [0.0144–0.0145] | 845 | 1.5 | 843.5 |
| 1024 (383) | 2 | 1.20 [1.12–1.31] | 1255 | 753.9 | 500.9 |
| 1024 | 8 | 1.12 [1.10–1.19] | 1343 | 188.5 | 1155 |
| 1024 | 16 | 0.899 [0.868–0.927] | 1678 | 188.5 | 1489 |

S wächst mit N, bleibt aber klein: bei N = 128 ist der parallele Lauf bis zu 69-mal langsamer (≈1.5 µs Rechnen
gegen ≈393 µs Sync bei T = 8); bei N = 1024 höchstens S = 1.20 (T = 2, Effizienz 0.60). T = 16 ist schlechter als
T = 8 (Überbelegung); bei T = 1 kostet cond nichts Messbares (S = 0.963 bzw. 1.02). Die Aufteilung ist eine
Schätzung (Rechnen ≈ T_seq/iters/min(T,P)); bei N = 1024, T = 1 ergibt sie −30 µs Sync, ist also nur auf wenige
Prozent genau. Eine Bandbreitengrenze ist nicht isolierbar, die Barrierenkosten überdecken alles. <!-- src: results/RUNLOG.md -->

# 6 Aufgabe 5 – Busy Waiting

**Spinlock (TTAS).** `lock`: `while (exchange(&locked, true, acquire)) while (load(&locked, relaxed))
cpu_relax();`, `unlock`: `store(&locked, false, release)`. *Ausschluss:* alle Änderungen von `locked` liegen in
einer Modifikationsreihenfolge, ein RMW liest den unmittelbar vorigen Wert; nach jedem `false` liest genau ein
Exchange `false`. *Ordnung:* der Release-Store des Unlock wird von der Acquire-Exchange des nächsten Besitzers
gelesen – *synchronizes-with* –, also happens-before jeder Schreibzugriff des vorigen kritischen Abschnitts jedem
Zugriff im nächsten. Acquire/Release genügt, weil nur diese paarweise Übergabe gebraucht wird; `seq_cst`
(`-DSPIN_SEQCST`) erzwänge eine unnötige globale Ordnung. Die innere `relaxed`-Schleife vergibt kein Eigentum und
liest die lokale Shared-Kopie der Line, statt bei jedem Versuch einen RFO auszulösen.
`cpu_relax` (`PAUSE`) ist nur ein CPU-Hinweis, keine Synchronisation. Der Lock ist **unfair** (Verhungern
theoretisch möglich).

**Spin-Barriere** (`count`, `generation` auf eigenen Lines): `my_gen = load(generation, acquire)` *vor* dem
Ankommen; `if (fetch_add(count, 1, acq_rel) == n−1) { store(count, 0, relaxed); fetch_add(generation, 1,
release); }` sonst `while (load(generation, acquire) == my_gen) cpu_relax();`. **Reset vor Publizieren** – umgekehrt
(n = 2): B publiziert `generation = 1`; A sieht es, betritt Runde 1 und zählt `count` auf 3; dann setzt B
`count = 0` und *löscht A's Ankunft*; B zählt auf 1 – kein `fetch_add` liefert je n−1, beide spinnen ewig (Mutant:
3/3 Timeouts). **Sichtbarkeit:** A schreibt Zeilen →sb A: `fetch_add(count, acq_rel)` → (Release-Sequenz der RMWs
auf `count`) → letzter Ankömmling L liest mit acquire →sb L: `fetch_add(generation, release)` →sw B:
`load(generation, acquire)` liest g+1 →sb B liest A's Zeilen. Durch Transitivität sieht B alle Schreibzugriffe;
dieselbe Kette durch B2 macht den `cur`-Swap sichtbar. Mit `relaxed` an `generation` bzw. `count` meldet TSan 3/3
einen Race. <!-- src: docs/reviews/A5-review.md -->

**Warum `volatile` nicht reicht:** es verhindert nur Weglassen/Zusammenfassen durch den Compiler, macht kein RMW
atomar (der `volatile`-Zähler in A1 verliert 75.6 % bei T = 8), erzeugt keine Happens-before-Kante, und ein
konkurrierender Zugriff bleibt nach C11 ein Data Race.

**E5a (Lock).** <!-- src: results/summary/E5a.md --> T = 1: Spin 7.15 vs. Mutex 18.7 ns/op (0.382, p = $1.1\cdot 10^{-5}$).
T = 8 = P: 72.4 vs. 66.1 ns/op, Spin **1.10× langsamer** (p = 0.0021) bei 1.67-facher CPU je Operation. T = 16: 155
vs. 86.0, **1.80× langsamer**, cpu/wall 7.76 (≤ P). Nach jedem Unlock reißen alle Spinner die Line per
Exchange an sich, der Mutex legt Verlierer schlafen. Eine Stufe T = C = 4 fehlt in der Minimalmatrix;
„Spin gewinnt bis T ≤ C“ ist nur bei T = 1 belegt.

<!-- src: results/summary/E5b.md -->
| T | Phase | imb | wall cond | wall spin | Wall-Quot. | CPU-Quot. | cpu/wall c / s | p |
|---|---|---|---|---|---|---|---|---|
| 4 | kurz | 1 | 3.33 s | 0.126 s | 0.0379 | 0.116 | 1.28 / 3.93 | 1.1e-5 |
| 4 | lang | 1 | 0.253 s | 0.165 s | 0.653 | 0.947 | 2.72 / 3.94 | 0.0021 |
| 4 | lang | 4 | 0.511 s | 0.266 s | 0.520 | 1.03 | 2.03 / 4.00 | 2.2e-5 |
| 8 | kurz | 1 | 7.89 s | 0.178 s | 0.0226 | 0.118 | 1.40 / 7.37 | 1.1e-5 |
| 8 | lang | 1 | 0.281 s | 0.175 s | 0.625 | 1.15 | 4.17 / 7.69 | 2.2e-5 |
| 8 | lang | 4 | 0.369 s | 0.207 s | 0.560 | 1.22 | 3.59 / 7.82 | 0.11 |
| 16 | kurz | 1 | 0.167 s | 2.61 s | 15.7 | 84.4 | 1.47 / 7.90 | 1.1e-5 |
| 16 | lang | 1 | 0.0797 s | 0.849 s | 10.7 | 22.7 | 3.69 / 7.87 | 1.1e-5 |

![E5b: cond- vs. Spin-Barriere im Gitter, Wall- und CPU-Zeit (Median, IQR; n=10, R=10)](../results/plots/E5b_bars.png){width=50%}
<!-- src: results/summary/E5b.md, results/plots/E5b_bars.png -->

**E5b (Gitter).** Quotient = spin/cond; kurz = N 128, lang = N 1024, imb = Mehrarbeit von Thread 0 (T = 16 mit
reduzierten Iterationen). *T ≤ P, kurz:* Spin 26–44× schneller, sogar mit **weniger CPU-Sekunden** (0.116/0.118),
weil cond so lange läuft; „höhere CPU-Kosten“ gilt nur je Wall-Sekunde. *Lang:* Spin bleibt schneller
(0.653/0.625) – gleiche Wall-Zeit ist widerlegt, da eine WSL2-cond-Überquerung (0.2–0.4 ms) gegen ≈1.4 ms Rechnen
nicht klein ist –, bei T = 8 aber mit mehr CPU (1.15). *Ungleichgewicht:* Spin hält cpu/wall ≈ T, Wartezeit wird
verbrannte CPU, cond schläft; der CPU-Quotient steigt mit imb (0.947 → 1.03, 1.15 → 1.22); bei T = 8, lang, imb = 4
ist die Wall-Differenz nicht signifikant (p = 0.11). *T > P:* Spin 10.7–15.7× langsamer bei 22.7–84.4× CPU; eine
Spin-Überquerung kostet 4.2 ms (T = 9) bzw. 8.3 ms (T = 16), cond 0.22/0.41 ms (E4a). *Kohärenz:* 112 → 206 → 430 ns
je Spin-Runde für T = 2 → 4 → 8, etwa linear: jedes Inkrement von `generation` invalidiert die Line bei allen
Spinnern, `count` ändern alle per RMW – ohne Hardwarezähler eine Deutung, keine Messung.

**Spinnen auf einen verdrängten Teilnehmer.** Bei T > P wartet ein Spinner auf eine Bedingung, die nur ein *nicht
laufender* Thread (letzter Ankömmling, Lock-Inhaber) herstellen kann, und belegt genau die CPU, die dieser bräuchte.
Der Scheduler sieht einen rechenbereiten Thread; der Spinner verbraucht seine Zeitscheibe ohne Fortschritt, erst
danach kommt der Gesuchte dran – daher ≈ eine Zeitscheibe (4.2–8.3 ms) statt 0.43 µs je Überquerung, bei mehreren
Spinnern je CPU mehrere. Bei ungleichen Prioritäten droht Prioritätsinversion. Blockieren gibt die CPU sofort ab.

**Viele Kerne garantieren keinen Gewinn:** Synchronisation ist ein serieller Anteil je Iteration (Amdahl); ist
die Arbeit je Thread (1.5 µs) klein gegen eine Überquerung, wird es mit mehr Threads langsamer (E4b). Dazu kommen
Kohärenzverkehr, Lastungleichgewicht (der Langsamste bestimmt jede Iteration), SMT (`local`: 5.4× bei T = 8) und
Überbelegung. **Busy Waiting lohnt**, wenn jeder Teilnehmer eine eigene CPU hat (T ≤ P, keine Fremdlast), die
Wartezeit kürzer ist als Schlafen + Wecken und die Phasen ausgeglichen sind (E5b kurz); sonst ist Blockieren
robuster und sparsamer – in der Praxis: kurz spinnen, dann blockieren.

# 7 Verifikation und Grenzen

<!-- src: docs/reviews/A1-review.md … A5-review.md, docs/STATUS.md -->
* **Tests:** `make test` 236/236 (M5-Review; am 06.12. erneut 236/236): C = 1, P/K bis 1024, n = 1, Jitter,
  Überbelegung, `taskset -c 0`, Referenzvergleich. Stress: u. a. 1 500 Puffer-, 1 100 Bank-, je 200 Barrieren- und
  Gitterläufe, je 40 mit T = 32 und auf einer CPU, 0 Fehler; alle Mutanten (`if`, `signal`, fehlender Reset, Prüfung
  außerhalb der Locks, vertauschtes Reset/Publish, `relaxed`) wurden erkannt.
* **Werkzeuge:** `run_sanitizers.sh all` 108/108 (M5-Review), `make tsan-test` am 06.12. 59/59. TSan ist auf allen
  korrekten Varianten sauber und **meldet** den `race`-Zähler und alle Negativkontrollen (ungeschützte Lesezugriffe,
  Gitter ohne B2, `relaxed`-Spin-Kopien, naive Reihenfolge) – sein Schweigen ist also aussagekräftig. memcheck:
  0 Fehler, alle Blöcke frei. Helgrind/DRD modellieren keine C11-Atomics und melden jede acquire/release-Übergabe
  als Race (False Positive); für die Spin-Pfade gilt TSan.
* **Zwei Helgrind-Suppressions:** in glibcs `__pthread_cond_wait_common`
  signalisiert glibc nach einem Timeout
  (`pthread_cond_timedwait`, A3-Auditor) bzw. bei einem möglicherweise gestohlenen Wakeup intern, während der Mutex
  des Wartenden frei ist („associated lock is not held“). Der Programmcode signalisiert stets unter dem Lock; die
  Einträge hängen an genau diesem Frame, ein eigenes Signal ohne Lock wird weiter gemeldet.

**Grenzen.** Tests und Werkzeuge sehen nur aufgetretene Verzahnungen und Pfade; sie beweisen keine Korrektheit –
das Argument sind die Invarianten und Beweise in Abschnitt 2–6. Spin bei T > P lief mit reduzierten Iterationen;
das Ausbleiben von Timeouts belegt dort *keine* Robustheit.

# 8 Fazit

Jede Synchronisationsentscheidung folgt aus einer benannten Invariante: Mutex serialisiert RMW (A1),
Prädikatschleifen mit Signal je Zustandsänderung und Broadcast bei `close` verhindern verlorene Wakeups (A2), die
globale Lock-Reihenfolge bricht zirkuläres Warten (A3), der Generationszähler trennt Runden (A4), Release/Acquire
liefert die Happens-before-Kanten der Spin-Primitive (A5). Synchronisation dominiert hier die Kosten: ein Mutex je
Inkrement ist bis zu 1150-mal teurer als lokales Zählen, das Gitter erreicht mit cond höchstens S = 1.20. Busy
Waiting ist bei eigener CPU je Thread und kurzen, ausgeglichenen Phasen klar überlegen, kippt bei Überbelegung
aber um eine Größenordnung ins Gegenteil. Mehr Kerne helfen nur, wenn die Arbeit je Synchronisation groß genug
ist; die absoluten Zahlen gelten nur für WSL2.
