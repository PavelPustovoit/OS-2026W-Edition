---
title: "Betriebssysteme WS 2026/27 – Übungsblatt 1: Nebenläufigkeit mit POSIX Threads"
author: "Pavlo Pustovoit"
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

Ich habe alle fünf Aufgaben in C11 gelöst und nur `pthread_mutex_*` und `pthread_cond_*` zur Synchronisation
benutzt; Atomics und Busy Waiting gibt es nur in Aufgabe 5. Jedes Programm prüft sein Ergebnis selbst. Pro Aufgabe
beschreibe ich, welche Daten geteilt werden, welche Bedingung (Invariante) immer gelten muss und wie ich sie
absichere. Die Messungen zeigen, was das kostet – sie beweisen aber nicht, dass der Code richtig ist.

<!-- src: results/env.txt, results/RUNLOG.md -->
| Merkmal | Wert |
|--|----------------|
| CPU | Intel i7-1185G7, 4 Kerne mit SMT, also P = 8 logische CPUs (C = 4 Kerne) |
| System | WSL2 unter Windows, Ubuntu 22.04.5, Kernel 6.18.58.1, 7.6 GiB RAM |
| Compiler | gcc 11.4.0, `-std=c11 -O2 -Wall -Wextra -Wpedantic -Werror -pthread` |
| CPU-Zeit | tick-basiert mit `HZ=250`, also ungenau bei Läufen unter ca. 100 ms |
| Messlauf | kleine Versuchsmatrix, R = 10 Wiederholungen, 520 Messungen, alle korrekt, kein Timeout (60 s pro Prozess), Seed 20261206 für die zufällige Reihenfolge |
| Parameter | E1: N pro Thread mutex 10⁶ (T = 1: 10⁷), local 2·10⁸; E5a: N = 10⁶ (T = 1: 10⁷); ausgewertet je Operation (ns/op), N geht also nicht in den Vergleich ein. E4a: Runden cond 10⁷ (T = 1), 2·10⁴ (T = 2), 4000 (3 ≤ T ≤ 8), 2000 (T > 8); spin 10⁷ (T = 1), 10⁶ (2 ≤ T ≤ 8), 100 (T > 8). E5b: 20 000 (kurz) bzw. 200 (lang) Iterationen, bei T = 16: 200 bzw. 50. Alle Details: `results/RUNLOG.md` |

**Wie ich gemessen habe.** Wall-Zeit mit `CLOCK_MONOTONIC`, CPU-Zeit mit `CLOCK_PROCESS_CPUTIME_ID`. Alle
Threads warten zuerst an einem Start-Gate; gemessen wird vom Öffnen des Gates bis zum letzten `pthread_join`,
Ausgaben und Prüfungen kommen danach. Pro Konfiguration gab es einen Prüflauf, einen Aufwärmlauf und 10 Messläufe
(eigene Prozesse, zufällige Reihenfolge). Ich gebe Median [Q1–Q3] an und vergleiche mit dem Mann-Whitney-U-Test
(bei 10 gegen 10 Läufe ist $p = 1.1\cdot 10^{-5}$ der kleinstmögliche Wert); Q1–Q3 zu allen Medianen stehen in
`results/summary/`. Spin/Mutex bzw. Spin/cond laufen immer mit identischer Arbeitslast. Gemessen wurden nur Release-Builds.

**Wichtige Einschränkung:** Der Rechner ist eine WSL2-VM. Dort ist das Aufwecken schlafender Threads (Futex)
sehr teuer, weil es über den Hypervisor geht; die absoluten Zeiten für Mutex und Condition Variable sind deshalb
nicht auf normales Linux übertragbar. <!-- src: results/RUNLOG.md -->

# 2 Aufgabe 1 – Gemeinsamer Zähler

T Threads erhöhen einen gemeinsamen Zähler `counter` je N-mal. Am Ende muss er genau T·N sein, er soll also immer
die Summe aller fertigen Erhöhungen enthalten.

* **mutex:** Um jedes `counter++` sperre ich einen Mutex. `counter++` besteht eigentlich aus Lesen, Addieren und
  Schreiben. Mit dem Mutex kann das immer nur ein Thread gleichzeitig tun, und nach dem Unlock sieht der nächste
  Thread garantiert den neuen Wert (das Unlock *happens-before* dem nächsten Lock).
* **local:** Jeder Thread zählt in einer eigenen lokalen Variable und addiert sie am Ende einmal unter dem Mutex.
* **race:** gar keine Synchronisation – absichtlich falsch, nur als Demo.

**Warum `race` nichts beweist.** Greifen zwei Threads ohne Synchronisation auf dieselbe normale Variable zu und
mindestens einer schreibt, ist das nach C11 (§5.1.2.4) ein *Data Race*, also undefiniertes Verhalten: Jedes Ergebnis
ist erlaubt, auch zufällig das richtige. Außerdem darf der Compiler annehmen, dass es keinen Race gibt, und die
Schleife z. B. zu `counter += N` zusammenfassen – dann sähe man keine Verluste mehr. Deshalb ist der Demo-Zähler
`volatile`; das macht `++` aber nicht atomar. Es gehen sehr viele Updates verloren:

<!-- src: results/summary/demos.md -->
| T | Läufe | erwartet | verloren (min / Median / max) | Median-Anteil | zufällig richtig |
|---|---|---|---|---|---|
| 2 | 10 | 2 000 000 | 835 908 / 949 850 / 991 398 | 47.5 % | 0/10 |
| 8 | 10 | 8 000 000 | 5 487 051 / 6 044 050 / 6 527 765 | 75.6 % | 0/10 |

Die Zeit von `race` vergleiche ich nirgends: Das Programm ist fehlerhaft und macht weniger Arbeit als verlangt.

![E1: Durchsatz von mutex und local (Median, IQR; n=10, R=10)](../results/plots/E1_throughput.png){width=34%}
<!-- src: results/summary/E1.md, results/plots/E1_throughput.png -->

**Messung E1.** Mit Mutex kostet eine Erhöhung 18.2 ns bei einem Thread, 84.2 ns bei zwei (4.6-mal so viel),
64.8 ns bei 8 und 85.5 ns bei 16 Threads – mehr Threads bringen also keinen höheren Durchsatz. Bei `local` sinkt
die Zeit von 0.380 ns (T = 1) über 0.193 ns (T = 2) auf 0.0698 ns (T = 8), das ist 5.4-mal so viel Durchsatz (nicht
8-mal, weil sich bei SMT zwei logische CPUs einen Kern teilen); bei 16 Threads bleibt es bei 0.0743 ns. Der Mutex
ist 47.8-mal (T = 1) bis 1150-mal (T = 16) langsamer (p = $1.1\cdot 10^{-5}$ bei jedem T).

*Warum?* Bei `mutex` brauchen alle Threads ständig dieselbe Cache-Line (den Mutex, dazu die von `counter`). Sie
muss bei jeder Erhöhung von Kern zu Kern wandern („Ping-Pong“). Wer den Lock nicht bekommt, schläft per Futex und
muss geweckt werden; das kostet CPU-Zeit ohne Fortschritt (bei T = 16 im Schnitt 7.49 CPUs belegt). `local` teilt
in der Schleife nichts. Eine leere `asm`-Anweisung verhindert, dass der Compiler die Schleife wegoptimiert; die
Zeit von `local` ist daher nur eine Untergrenze (ein Register-Add), nicht „dieselbe Arbeit ohne Lock“.
<!-- src: docs/reviews/A1-review.md -->

# 3 Aufgabe 2 – Bounded Buffer

Der Puffer ist ein Ringpuffer `buf[C]` mit `head`, `tail`, `count` und einem Flag `closed`. Alles davon schützt ein
einziger Mutex. Dazu gibt es zwei Condition Variables: auf `not_full` warten nur Produzenten, auf `not_empty` nur
Konsumenten. Immer wenn der Mutex frei ist, gilt: `0 ≤ count ≤ C`, die Elemente liegen in FIFO-Reihenfolge ab
`head`, `closed` wird nur von 0 auf 1 gesetzt und nach `close` wird nichts mehr eingefügt.

**Warten mit `while`.** Ein Produzent wartet mit `while (count == C && !closed)`, ein Konsument mit
`while (count == 0 && !closed)`. Ein einfaches `if` würde nicht reichen, aus zwei Gründen:
(1) Ein Thread darf ohne Signal aufwachen (*Spurious Wakeup*). (2) Zwischen dem Signal und dem Moment, in dem der
geweckte Konsument den Mutex wieder bekommt, kann ein anderer Konsument kommen und das Element nehmen (*gestohlener
Wakeup*). In beiden Fällen muss der Thread die Bedingung neu prüfen und eventuell weiter warten.

**Signal oder Broadcast?** Nach einem `put` reicht ein `signal` auf `not_empty`: Es gibt genau ein neues
Element, also kann nur ein Konsument weitermachen, und auf `not_empty` warten nur Konsumenten. Für `get` gilt das
Gleiche. Bei `close` ändert sich die Bedingung aber für *alle* Wartenden, deshalb dort ein Broadcast auf beide
Condition Variables. <!-- src: docs/reviews/A2-review.md -->

**Close.** `main` wartet auf alle Produzenten und ruft dann `bb_close` auf. Die Konsumenten holen den Rest ab und
bekommen erst bei leerem Puffer `BB_CLOSED`; da nichts mehr nachkommt, enden alle. Ein `put` nach `close`
speichert nichts und gibt `BB_CLOSED` zurück.

**Prüfung „genau einmal“.** Jeder Produzent erzeugt eindeutige IDs `p·M + i`, `main` zählt nach dem Join, wie
oft jede ID bei den Konsumenten ankam: genau einmal. Außerdem prüfe ich die FIFO-Reihenfolge pro Produzent. Mit
C ∈ {1, 2, 16}, sechs Kombinationen von Produzenten/Konsumenten und mit/ohne 50 µs Jitter liefen **36 von 36
Konfigurationen** fehlerfrei. <!-- src: results/summary/demos.md -->

# 4 Aufgabe 3 – Kontotransfers

Jedes Konto `acc[i]` hat einen Kontostand und einen eigenen Mutex. Es muss immer gelten: Die Summe aller Konten
bleibt A·B, kein Konto wird jemals negativ, und erfolgreiche plus abgelehnte Transfers ergeben T·X. Für einen
Transfer sperre ich beide Konten und mache erst dann Prüfung, Abbuchung und Gutschrift. Kein anderer Thread kann
dazwischen etwas sehen, weil er dafür einen der beiden Locks bräuchte.

**Warum es keinen Deadlock gibt.** Ich sperre immer zuerst das Konto mit dem kleineren Index. Ein Thread, der
blockiert, hält also höchstens einen Lock mit *kleinerem* Index und wartet auf einen mit *größerem* Index. Für einen
Deadlock bräuchte man einen Kreis: Thread 1 wartet auf Thread 2, …, der letzte wartet wieder auf Thread 1. Entlang
eines solchen Kreises müssten die Indizes immer größer werden und am Ende wieder beim Anfang ankommen – das geht
nicht. Damit ist die Coffman-Bedingung „zirkuläres Warten“ ausgeschlossen. Die anderen Locks im Programm
(`done_m`, Start-Gate) werden nie zusammen mit einem Konto-Lock gehalten, und der Watchdog benutzt nur `trylock`.
<!-- src: docs/reviews/A3-review.md -->

**Der naive Fall.** Sperrt man erst `from` und dann `to`, kann Folgendes passieren: Thread 1 (0→1) sperrt Konto 0,
Thread 2 (1→0) sperrt Konto 1, und jeder wartet auf das Konto des anderen. In der Demo (2 Konten, 2 Threads, je 10⁶
Transfers) passierte das in **10 von 10** Läufen; die geordnete Variante lief 10 von 10 Mal durch. Der
gdb-Backtrace zeigt beide Threads in `bank_transfer` beim Warten auf den Lock. Ein Watchdog erkennt den Deadlock
nach 5 s (wann er genau eintrat, habe ich nicht gemessen); er erkennt nur (über `CLOCK_REALTIME`, das springen kann) und synchronisiert nichts. <!-- src: results/summary/demos.md, results/logs/E3d_deadlock_bt.txt, docs/reviews/A3-review.md -->

**Konsistenter Snapshot.** Ein Auditor-Thread sperrt *alle* Konten in derselben Reihenfolge (also ohne
Deadlock) und bildet die Summe. Solange er alle Locks hält, kann kein Transfer halb fertig sein.

**Zufallszahlen.** Jeder Thread hat einen eigenen Zufallsgenerator, gestartet aus Seed und Thread-Nummer, und
verbraucht pro Vorschlag genau drei Zahlen, egal ob der Transfer klappt. Die Vorschläge von Thread 0 sind deshalb
bei T = 2 und T = 8 identisch. Trotzdem schwankt die Zahl erfolgreicher Transfers (T = 8: 635 538 bis 637 601, 10
verschiedene Werte in 10 Läufen), weil die Threads jedes Mal anders verzahnt sind; die Invarianten hielten immer.
<!-- src: results/summary/demos.md -->

# 5 Aufgabe 4 – Barriere und Jacobi-Gitter

**Barriere.** Sie hat einen Zähler `count` und eine Rundennummer `generation`, beides unter einem Mutex. Jeder
Thread merkt sich beim Ankommen die aktuelle Runde (`my_gen`) und erhöht `count`. Der letzte Thread setzt `count`
auf 0 zurück, erhöht `generation` und weckt alle mit einem Broadcast. Die anderen warten mit
`while (generation == my_gen)`.

Die Rundennummer ist nötig, weil ein schneller Thread sofort wieder ankommen kann. Beispiel mit 3 Threads: A und B
warten in Runde g. C kommt als Letzter, setzt `count = 0`, `generation = g+1`, weckt alle – und kommt sofort wieder
an. Er merkt sich g+1 und wartet. A und B sehen dann `generation ≠ g` und gehen weiter; C wartet richtig in Runde
g+1, bis A und B dort ankommen. Mit n = 1 ist jeder Thread sofort der Letzte und wartet nie.
<!-- src: docs/reviews/A4-review.md -->

**Tests.** In `barrier_test` erhöht jeder Thread pro Runde einen Zähler `arrived`, geht durch die Barriere und
prüft, ob `arrived` genau (r+1)·T ist. Getestet wird auch n = 1, zufällige Wartezeiten und mehr Threads als CPUs.
Ein Hilfsthread kann künstliche Spurious Wakeups erzeugen (`--spurious-us`); damit fällt ein `if` statt `while`
auf. Ob wirklich alle Wartenden geweckt werden, prüft dieser Test aber nicht, das zeigen die Läufe ohne ihn.

**Gitter.** Zwei Puffer `u[0]`, `u[1]` und ein Index `cur`, welcher gerade gelesen wird. Jeder Thread rechnet
einen Block Zeilen. Ablauf pro Iteration: eigene Zeilen von `src` nach `dst` rechnen → **Barriere 1** → Thread 0
tauscht `cur` → **Barriere 2**. Barriere 1: alle Zeilen sind fertig, bevor jemand sie liest (man braucht auch die
Randzeilen der Nachbarn), und niemand liest mehr das alte `cur`, während Thread 0 es ändert. Barriere 2: alle sehen
das neue `cur`, und kein schneller Thread schreibt schon in einen Puffer, den ein langsamer noch liest. Ohne eine der
beiden waren jeweils 20 von 20 Läufen falsch. Threads ohne eigene Zeilen gehen trotzdem durch beide Barrieren. Das
Ergebnis vergleiche ich mit einer sequentiellen Rechnung (Toleranz $10^{-9}$, Abweichung immer 0).

**Was die Synchronisation kostet.** <!-- src: results/summary/E4a.md --> Eine Barriere mit Condition Variable
kostet hier 24.9 µs (2 Threads), 81.4 µs (4), 191 µs (8) und 413 µs (16); das liegt an den teuren
Futex-Wakeups unter WSL2 (RUNLOG). Pro Iteration braucht das Gitter zwei Barrieren:

<!-- src: results/summary/E4b.md -->
| N (Iter.) | T | Speed-up S [Q1–Q3] | µs/Iter. | Rechnen (gesch.) | Sync (gesch.) |
|---|---|---|---|---|---|
| 128 (25 195) | 2 | 0.213 [0.212–0.214] | 57.3 | 6.1 | 51.2 |
| 128 | 8 | 0.0310 [0.0309–0.0312] | 394.7 | 1.5 | 393.2 |
| 128 | 16 | 0.0145 [0.0144–0.0145] | 845 | 1.5 | 843.5 |
| 1024 (383) | 2 | 1.20 [1.12–1.31] | 1255 | 753.9 | 500.9 |
| 1024 | 8 | 1.12 [1.10–1.19] | 1343 | 188.5 | 1155 |
| 1024 | 16 | 0.899 [0.868–0.927] | 1678 | 188.5 | 1489 |

Bei einem kleinen Gitter (N = 128) wird es parallel sogar viel *langsamer*, bis zu 69-mal: Jeder Thread rechnet nur
etwa 1.5 µs pro Iteration, wartet aber etwa 393 µs an den Barrieren. Beim großen Gitter (N = 1024) gibt es einen
kleinen Gewinn, höchstens S = 1.20 bei 2 Threads. Mit 16 Threads ist es schlechter als mit 8, weil es mehr Threads
als CPUs gibt. Mit einem Thread kostet die Barriere praktisch nichts (S = 0.963 bzw. 1.02). Die Aufteilung in Rechnen
und Sync ist nur geschätzt; bei N = 1024 und einem Thread ergibt sie sogar −30 µs, sie ist also nur auf wenige
Prozent genau. <!-- src: results/RUNLOG.md -->

# 6 Aufgabe 5 – Busy Waiting

**Spinlock.** Ich verwende einen Test-and-Test-and-Set-Lock. Zum Sperren setzt ein Thread `locked` mit
`atomic_exchange` auf `true`; kommt `false` zurück, hat er den Lock. Sonst liest er nur (`atomic_load`), bis der Lock
frei aussieht, und versucht es erneut. Weil `exchange` atomar ist, kann nach jedem Freigeben nur ein Thread `false`
lesen. Das reine Lesen erzeugt keinen Cache-Verkehr, solange der Lock belegt ist.

*Speicherordnung:* Freigeben ist ein `store` mit `release`, Sperren ein `exchange` mit `acquire`. Liest der
Acquire den vom Release geschriebenen Wert, entsteht *synchronizes-with*: Alles, was der vorige Besitzer geschrieben
hat, ist für den neuen sichtbar. Mehr braucht ein Lock nicht; `seq_cst` würde eine globale Reihenfolge erzwingen,
die hier keiner braucht. Der Lock ist nicht fair, ein Thread könnte theoretisch immer verlieren.

**Spin-Barriere.** Sie funktioniert wie die Barriere aus Aufgabe 4, nur mit Atomics: Jeder liest die Runde
`generation` und erhöht `count` mit `fetch_add`. Der Letzte setzt `count` auf 0 und erhöht *danach*
`generation`; die anderen lesen `generation` in einer Schleife, bis sie sich ändert. Die Reihenfolge ist wichtig:
Würde der Letzte zuerst `generation` erhöhen, könnte ein schneller Thread schon in der nächsten Runde `count`
erhöhen, und das anschließende Zurücksetzen würde diese Ankunft löschen. Dann warten alle ewig (ein solcher
Mutant hing in 3 von 3 Läufen).

*Warum die Gitterwerte nach der Barriere sichtbar sind:* Thread A schreibt seine Zeilen und erhöht dann `count`
(release). Der letzte Thread liest `count` mit acquire, sieht also A's Zeilen, und erhöht danach `generation`
(release). Thread B liest die neue `generation` mit acquire. Weil *happens-before* transitiv ist, sieht B damit
alle Zeilen von A. Dasselbe gilt in Barriere 2 für das neue `cur`. Wenn ich in einer Testkopie `relaxed` statt
release/acquire verwende, meldet ThreadSanitizer sofort einen Data Race. <!-- src: docs/reviews/A5-review.md -->

**Warum `volatile` nicht reicht:** Es sorgt nur dafür, dass jeder Zugriff wirklich ausgeführt wird. `++` wird
nicht atomar (siehe 75.6 % Verlust in Aufgabe 1), andere Daten werden nicht sichtbar, und nach C11 bleibt es ein
Data Race. Auch `cpu_relax()` (x86-Befehl `PAUSE`) ist nur ein Hinweis an die CPU, keine Synchronisation.

**Messung E5a (Lock).** <!-- src: results/summary/E5a.md --> Mit einem Thread ist der Spinlock schneller: 7.15 ns
statt 18.7 ns pro Erhöhung (p = $1.1\cdot 10^{-5}$). Mit 8 Threads (= P) ist er schon etwas langsamer: 72.4 [68.2–75.4] ns
gegenüber 66.1 [64.0–67.6] ns (1.10-mal, p = 0.0021), und er braucht pro Erhöhung 1.67-mal so viel CPU-Zeit. Mit 16 Threads ist
er 1.80-mal langsamer (155 ns gegenüber 86.0 ns). Nach jedem Freigeben stürzen sich alle Spinner auf die Cache-Line,
während der Mutex die Verlierer schlafen legt. Einen Messpunkt bei T = 4 = C hatte die kleine Matrix nicht.

<!-- src: results/summary/E5b.md -->
| T | Phase | Ungl. | Wall cond | Wall spin | spin/cond Wall | spin/cond CPU | p |
|---|---|---|---|---|---|---|---|
| 4 | kurz | 1 | 3.33 s | 0.126 s | 0.0379 | 0.116 | 1.1e-5 |
| 4 | lang | 1 | 0.253 s | 0.165 s | 0.653 | 0.947 | 0.0021 |
| 4 | lang | 4 | 0.511 s | 0.266 s | 0.520 | 1.03 | 2.2e-5 |
| 8 | kurz | 1 | 7.89 s | 0.178 s | 0.0226 | 0.118 | 1.1e-5 |
| 8 | lang | 1 | 0.281 s | 0.175 s | 0.625 | 1.15 | 2.2e-5 |
| 8 | lang | 4 | 0.369 s | 0.207 s | 0.560 | 1.22 | 0.11 |
| 16 | kurz | 1 | 0.167 s | 2.61 s | 15.7 | 84.4 | 1.1e-5 |
| 16 | lang | 1 | 0.0797 s | 0.849 s | 10.7 | 22.7 | 1.1e-5 |

![E5b: Barriere mit Condition Variable gegen Spin-Barriere im Gitter, Wall- und CPU-Zeit (Median, IQR; n=10, R=10)](../results/plots/E5b_bars.png){width=42%}
<!-- src: results/summary/E5b.md, results/plots/E5b_bars.png -->

**Messung E5b (Gitter).** „Kurz“ = N 128, „lang“ = N 1024; bei Ungleichgewicht 4 rechnet Thread 0 viermal.

* *Genug CPUs, kurze Phasen:* Spin ist 26- bis 44-mal schneller und braucht insgesamt sogar weniger CPU-Zeit
  (0.116 bzw. 0.118), weil der cond-Lauf so lange dauert.
* *Lange Phasen:* Erwartet hatte ich gleich schnell; Spin war trotzdem schneller (0.653 bzw. 0.625), weil eine
  cond-Barriere unter WSL2 ca. 0.1–0.4 ms kostet, neben ca. 1.4 ms Rechnen. Bei T = 8 brauchte Spin mehr CPU (1.15).
* *Ungleiche Arbeit:* Spinnend wird das Warten auf Thread 0 zu verbrannter CPU-Zeit (Mehrverbrauch steigt: 0.947 →
  1.03, 1.15 → 1.22), mit cond schlafen die Threads. Bei T = 8, lang, Ungl. 4 ist der Unterschied nicht signifikant (p = 0.11).
* *Mehr Threads als CPUs (T = 16):* Spin ist 10.7- bis 15.7-mal langsamer bei 22.7- bis 84.4-mal so viel CPU; eine
  Spin-Barriere kostet 4.2 ms (T = 9) bzw. 8.3 ms (T = 16), die cond-Barriere 0.22 bzw. 0.41 ms.
* *Cache:* Pro Spin-Runde 112, 206, 430 ns bei 2, 4, 8 Threads, etwa linear – vermutlich, weil jede Änderung von
  `generation` die Cache-Line bei allen Wartenden ungültig macht (ohne Hardware-Zähler nicht gemessen).
<!-- src: results/summary/E4a.md, results/RUNLOG.md -->

**Spinnen auf einen Thread, der gerade nicht läuft.** Bei mehr Threads als CPUs ist manchmal genau der Thread, auf
den alle warten (letzter an der Barriere oder Lock-Besitzer), gerade nicht dran. Die anderen spinnen auf den CPUs,
die er bräuchte; für den Scheduler sind sie beschäftigt. Jeder Spinner läuft also seine Zeitscheibe ohne Fortschritt
ab, erst danach kommt der gesuchte Thread dran. Deshalb kostet eine Barriere dann etwa eine Zeitscheibe (4.2–8.3 ms)
statt 0.43 µs; bei verschiedenen Prioritäten droht sogar Prioritätsinversion. Ein blockierender Thread gibt die CPU
sofort frei.

**Mehr Kerne bringen nicht automatisch mehr:** Synchronisation läuft nicht parallel (Amdahl), dazu kommen
Cache-Verkehr, ungleiche Arbeit, SMT (8 logische CPUs = 4 Kerne) und Überbelegung. **Busy Waiting lohnt sich** nur,
wenn jeder Thread eine eigene CPU hat, die Wartezeiten kurz sind und die Arbeit gleichmäßig verteilt ist; sonst ist
Blockieren besser. In der Praxis spinnt man oft kurz und blockiert danach.

# 7 Überprüfung und Grenzen

<!-- src: docs/reviews/A1-review.md … A5-review.md, docs/STATUS.md -->
* **Tests:** `make test` besteht 236 von 236 Fällen (im Review und am 06.12. erneut), u. a. mit C = 1, bis zu 1024
  Produzenten/Konsumenten, n = 1, Überbelegung und nur einer CPU; dazu z. B. 1 500 Puffer- und 1 100 Bankläufe ohne
  Fehler. Absichtlich eingebaute Fehler (`if` statt `while`, `signal` statt Broadcast, falsche Reihenfolge, `relaxed`)
  wurden alle erkannt.
* **Werkzeuge:** Alle Sanitizer-Tests bestehen (108/108 im Review, `make tsan-test` am 06.12. 59/59).
  ThreadSanitizer findet in den richtigen Varianten nichts, meldet aber den absichtlichen Race und extra eingebaute
  Negativ-Beispiele – das Werkzeug funktioniert also. memcheck: keine Fehler, keine Lecks. Helgrind und DRD verstehen
  keine C11-Atomics, für Aufgabe 5 nutze ich deshalb nur ThreadSanitizer. Zwei Helgrind-Meldungen („associated lock
  is not held“) kommen aus dem Inneren von glibcs `pthread_cond_wait`/`timedwait`, das dort intern ohne Lock
  signalisiert; sie sind unterdrückt, und zwar nur für genau diese glibc-Stelle. Mein Code signalisiert immer mit Lock.

**Grenzen.** Tests finden nur Fehler in Abläufen, die tatsächlich vorkommen; sie beweisen keine Korrektheit. Die
eigentliche Begründung sind die Argumente in Abschnitt 2 bis 6. Dass Spin mit 16 Threads keinen Timeout hatte, liegt
nur an den verkürzten Läufen.

# 8 Fazit

Jede Synchronisation folgt aus einer Bedingung, die immer gelten muss: Mutex gegen verlorene Updates (A1),
`while`-Schleifen mit Signal/Broadcast gegen verpasste Wakeups (A2), feste Sperr-Reihenfolge gegen Deadlocks (A3),
Rundennummer gegen vermischte Runden (A4), release/acquire für die Sichtbarkeit (A5). Synchronisation ist auf diesem
Rechner teuer (Mutex bis 1150-mal langsamer als lokal, Gitter höchstens 1.20-mal schneller). Busy Waiting ist schnell,
solange jeder Thread eine eigene CPU hat, bricht aber bei Überbelegung stark ein.

