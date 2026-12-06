#!/usr/bin/env bash
# Functional test matrix (release build). Prints "PASS <name>" / "FAIL <name>" per case and
# exits with a non-zero status if any case failed.
#   BIN_DIR=build/release bash tests/run_tests.sh
set -euo pipefail

cd "$(dirname "$0")/.."
BIN_DIR=${BIN_DIR:-build/release}

passes=0
fails=0
pass() { echo "PASS $1"; passes=$((passes + 1)); }
fail() { echo "FAIL $1${2:+ ($2)}"; fails=$((fails + 1)); }
info() { echo "INFO $1"; }

# expect_exit <name> <expected-exit-code> <cmd...>
expect_exit() {
    local name=$1 want=$2; shift 2
    local got=0
    "$@" >/dev/null 2>&1 || got=$?
    if [[ $got -eq $want ]]; then pass "$name"; else fail "$name" "exit $got, expected $want"; fi
}

# check_csv <name> <expected-lines> <prog> <variant> <threads> <cmd...>
# Runs cmd (which must use --csv), requires exit 0, the given number of lines, 10 fields per line,
# matching prog/variant/threads columns, and ok=1 on every line.
check_csv() {
    local name=$1 lines=$2 prog=$3 variant=$4 threads=$5; shift 5
    local out rc=0
    out=$("$@" 2>&1) || rc=$?
    if [[ $rc -ne 0 ]]; then fail "$name" "exit $rc: $out"; return; fi
    local bad
    bad=$(awk -F, -v n="$lines" -v p="$prog" -v v="$variant" -v t="$threads" '
        NF != 10 || $1 != p || $2 != v || $3 != t || $10 != 1 { print "bad line: " $0; bad = 1 }
        END { if (NR != n) print "got " NR " lines, expected " n }' <<<"$out")
    if [[ -n $bad ]]; then fail "$name" "$bad"; else pass "$name"; fi
}

# ------------------------------------------------------------------------------- A1 counter ----
if [[ -x $BIN_DIR/counter ]]; then
    C=$BIN_DIR/counter
    echo "== A1 counter =="

    # Correct variants must give exactly T*N for every T (exit code 0 and ok=1).
    for v in mutex local spin; do
        for t in 1 2 8 32; do
            n=100000
            # spin with T > #CPUs is slow (preempted lock holder); keep the test short.
            [[ $v == spin && $t -gt 8 ]] && n=20000
            check_csv "counter $v T=$t N=$n" 1 counter "$v" "$t" "$C" --variant "$v" --threads "$t" --n "$n" --csv
        done
    done

    # Human-readable mode reports the exact expected value.
    out=$("$C" --variant mutex --threads 4 --n 25000 2>&1) || true # a crash must reach the summary
    if grep -q 'expected=100000 actual=100000 lost=0' <<<"$out"; then pass "counter text output"; else fail "counter text output" "$out"; fi

    # --reps R prints exactly R CSV lines, rep column 0..R-1.
    check_csv "counter --reps 5" 5 counter mutex 2 "$C" --variant mutex --threads 2 --n 1000 --reps 5 --csv
    reps=$("$C" --variant local --threads 2 --n 10 --reps 3 --csv | cut -d, -f7 | tr '\n' ' ')
    if [[ $reps == "0 1 2 " ]]; then pass "counter rep column"; else fail "counter rep column" "$reps"; fi

    # local must really do N private adds (review A1 F1: -O2 used to fold the loop into `local = n`,
    # making the time independent of N). Min wall time of 3 reps, T=1: N=1e9 must take >= 10x N=1e6
    # (ideal ratio ~1000x; 10x leaves ample room for timer noise and thread start/join overhead).
    min_wall() { "$C" --variant local --threads 1 --n "$1" --reps 3 --csv | cut -d, -f8 | sort -g | head -n1; }
    w_small=$(min_wall 1e6 || true)
    w_big=$(min_wall 1e9 || true)
    if [[ -n $w_small && -n $w_big ]] && awk -v a="$w_small" -v b="$w_big" 'BEGIN { exit !(b >= 10 * a) }'; then
        pass "counter local time grows with N (1e6: ${w_small}s, 1e9: ${w_big}s)"
    else
        fail "counter local time grows with N" "1e6: ${w_small:-?}s, 1e9: ${w_big:-?}s - loop folded by the compiler?"
    fi

    # race: INTENDED data race. Only report lost updates, never fail on a wrong value.
    for t in 2 4 8; do
        line=$("$C" --variant race --threads "$t" --n 1000000) || { fail "counter race T=$t" "non-zero exit"; continue; }
        lost=$(sed -n 's/.* lost=\([0-9-]*\) .*/\1/p' <<<"$line")
        info "counter race T=$t N=1e6: lost updates = $lost (informational, not a test criterion)"
    done

    # CLI contract: exit 2 on usage errors, 0 for --help.
    expect_exit "counter --help"            0 "$C" --help
    expect_exit "counter bad variant"       2 "$C" --variant foo
    expect_exit "counter threads=0"         2 "$C" --threads 0
    expect_exit "counter n=0"               2 "$C" --n 0
    expect_exit "counter n not a number"    2 "$C" --n 12abc
    expect_exit "counter unknown option"    2 "$C" --bogus
    expect_exit "counter missing argument"  2 "$C" --threads
    expect_exit "counter stray argument"    2 "$C" extra
    expect_exit "counter hex rejected"      2 "$C" --n 0x10
    expect_exit "counter leading space"     2 "$C" --n " 10"
    check_csv "counter accepts 1e3 notation" 1 counter mutex 2 "$C" --threads 2 --n 1e3 --csv
else
    fail "counter binary missing" "$BIN_DIR/counter (run make)"
fi

# ------------------------------------------------------------------------- A2 bounded buffer ----
# Every run is wrapped in `timeout`, so a lost wake-up (hang) shows up as FAIL (exit 124), not as a
# hanging test suite.
TO="timeout 60"
if [[ -x $BIN_DIR/buffer ]]; then
    B=$BIN_DIR/buffer
    echo "== A2 bounded buffer =="

    # Close semantics: put after close -> BB_CLOSED, blocked consumers/producers woken by close, drain.
    out=$($TO "$B" --selftest 2>&1) && rc=0 || rc=$?
    if [[ $rc -eq 0 ]] && ! grep -q '^FAIL' <<<"$out"; then pass "buffer --selftest (close semantics)"
    else fail "buffer --selftest (close semantics)" "exit $rc: $(grep -m1 '^FAIL' <<<"$out" || true)"; fi
    grep '^INFO' <<<"$out" | sed 's/^INFO /INFO buffer selftest: /' || true

    # Functional matrix (EXPERIMENTS.md E2): C x (P,K) x jitter. Each run checks: every id exactly once,
    # count == P*M, FIFO per producer, no rejected put, put/get after close -> BB_CLOSED, termination.
    for c in 1 2 16; do
        for pk in "1 1" "1 4" "4 1" "4 4" "8 2" "2 8"; do
            read -r p k <<<"$pk"
            check_csv "buffer C=$c P=$p K=$k M=2000 jitter=0" 1 buffer cond $((p + k)) \
                $TO "$B" --capacity "$c" --producers "$p" --consumers "$k" --items 2000 --csv
            check_csv "buffer C=$c P=$p K=$k M=500 jitter=50us" 1 buffer cond $((p + k)) \
                $TO "$B" --capacity "$c" --producers "$p" --consumers "$k" --items 500 --jitter-us 50 --csv
        done
    done
    # Larger run at C=1 (strict alternation, most waits) and many threads with a big buffer.
    check_csv "buffer C=1 P=4 K=4 M=10000" 1 buffer cond 8 $TO "$B" --capacity 1 --producers 4 --consumers 4 --items 10000 --csv
    check_csv "buffer C=64 P=16 K=16 M=2000" 1 buffer cond 32 $TO "$B" --capacity 64 --producers 16 --consumers 16 --items 2000 --csv
    check_csv "buffer C=1 P=1 K=1 M=1" 1 buffer cond 2 $TO "$B" --capacity 1 --producers 1 --consumers 1 --items 1 --csv
    # More consumers than items: most consumers get nothing and must still end (close + broadcast).
    check_csv "buffer P=1 K=16 M=3 (idle consumers end)" 1 buffer cond 17 $TO "$B" --capacity 4 --producers 1 --consumers 16 --items 3 --csv

    # CSV columns: param1 = C, param2 = p=P;k=K, param3 = m=M;j=J; --reps prints R lines, rep 0..R-1.
    line=$($TO "$B" --capacity 3 --producers 2 --consumers 5 --items 10 --jitter-us 7 --csv 2>&1 || true)
    if [[ $(cut -d, -f1-7,10 <<<"$line") == "buffer,cond,7,3,p=2;k=5,m=10;j=7,0,1" ]]; then pass "buffer CSV columns"
    else fail "buffer CSV columns" "$line"; fi
    check_csv "buffer --reps 4" 4 buffer cond 4 $TO "$B" --threads 2 --items 100 --reps 4 --csv
    reps=$($TO "$B" --threads 1 --items 10 --reps 3 --csv | cut -d, -f7 | tr '\n' ' ')
    if [[ $reps == "0 1 2 " ]]; then pass "buffer rep column"; else fail "buffer rep column" "$reps"; fi
    # --threads T = P = K = T; explicit --producers/--consumers win regardless of order.
    check_csv "buffer --threads 3" 1 buffer cond 6 $TO "$B" --threads 3 --items 100 --csv
    check_csv "buffer --producers 1 --threads 3" 1 buffer cond 4 $TO "$B" --producers 1 --threads 3 --items 100 --csv

    # Human-readable mode.
    out=$($TO "$B" --capacity 2 --producers 3 --consumers 2 --items 1000 2>&1) || true
    if grep -q 'expected=3000 consumed=3000 missing=0 duplicates=0 out_of_range=0 fifo_violations=0 early_ends=0 rejected_puts=0 put_after_close=BB_CLOSED get_after_close=BB_CLOSED' <<<"$out" &&
        grep -q -- '-> OK$' <<<"$out"; then pass "buffer text output"; else fail "buffer text output" "$out"; fi

    # CLI contract.
    expect_exit "buffer --help"              0 "$B" --help
    expect_exit "buffer capacity=0"          2 "$B" --capacity 0
    expect_exit "buffer producers=0"         2 "$B" --producers 0
    expect_exit "buffer consumers=0"         2 "$B" --consumers 0
    expect_exit "buffer threads=0"           2 "$B" --threads 0
    expect_exit "buffer items=0"             2 "$B" --items 0
    expect_exit "buffer negative jitter"     2 "$B" --jitter-us -1
    expect_exit "buffer P*M too large"       2 "$B" --producers 1000 --items 1e5
    expect_exit "buffer items not a number"  2 "$B" --items 5x
    expect_exit "buffer unknown option"      2 "$B" --bogus
    expect_exit "buffer missing argument"    2 "$B" --capacity
    expect_exit "buffer stray argument"      2 "$B" extra
else
    fail "buffer binary missing" "$BIN_DIR/buffer (run make)"
fi

# ------------------------------------------------------------------------------ A3 bank ----
# Every run has a hard bound: `timeout 60` around the process AND the program's own watchdog
# (--deadlock-timeout 30), so a deadlock (e.g. a wrong lock order or a forgotten unlock) shows up as
# FAIL, never as a hanging test suite. The naive deadlock demo is NOT part of this suite
# (tests/deadlock_demo.sh runs it separately).
if [[ -x $BIN_DIR/bank ]]; then
    K=$BIN_DIR/bank
    WD="--deadlock-timeout 30"
    echo "== A3 bank =="

    # Ordered transfers: sum preserved, no balance negative at any time (low-water mark), ok + rejected
    # == T*X (exit 0, ok=1).
    # A=2 is maximal contention; B=100 M=100 keeps balances near 0, so a check outside the locks
    # would quickly overdraw an account; T=1 additionally compares with a sequential replay.
    for t in 1 2 8 32; do
        for a in 2 16 1000; do
            check_csv "bank ordered T=$t A=$a B=1000 M=500" 1 bank ordered "$t" \
                $TO "$K" --threads "$t" --accounts "$a" --transfers 20000 $WD --csv
        done
        check_csv "bank ordered T=$t A=4 B=100 M=100 (tight)" 1 bank ordered "$t" \
            $TO "$K" --threads "$t" --accounts 4 --initial 100 --max-amount 100 --transfers 50000 $WD --csv
    done
    check_csv "bank ordered T=8 A=2 B=0 (everything rejected)" 1 bank ordered 8 \
        $TO "$K" --threads 8 --accounts 2 --initial 0 --transfers 1000 $WD --csv
    check_csv "bank ordered T=16 A=8 X=1e5 reps=3" 3 bank ordered 16 \
        $TO "$K" --threads 16 --accounts 8 --transfers 1e5 --reps 3 $WD --csv

    # Auditor: consistent snapshots (all locks in index order) while transfers run; every snapshot
    # must have sum == A*B and min >= 0. audit-us 0 = back-to-back snapshots (most interleavings).
    for t in 2 8; do
        for a in 2 16; do
            check_csv "bank audit T=$t A=$a audit-us=0" 1 bank ordered "$t" \
                $TO "$K" --threads "$t" --accounts "$a" --initial 100 --max-amount 100 --transfers 20000 --audit --audit-us 0 $WD --csv
        done
    done
    check_csv "bank audit T=4 A=1000 audit-us=100" 1 bank ordered 4 \
        $TO "$K" --threads 4 --accounts 1000 --transfers 20000 --audit --audit-us 100 $WD --csv
    out=$($TO "$K" --threads 8 --accounts 16 --transfers 50000 --audit --audit-us 0 $WD 2>&1) || true
    snaps=$(sed -n 's/.* snapshots=\([0-9]*\) bad_snapshots=0 .*-> OK$/\1/p' <<<"$out")
    if [[ -n $snaps && $snaps -ge 2 ]]; then pass "bank audit takes snapshots during the run ($snaps, all consistent)"
    else fail "bank audit takes snapshots during the run" "$out"; fi

    # Done monitor: main AND the auditor wait on done_cv, so a finishing worker must broadcast. With a
    # 1 s snapshot period the auditor is almost always inside pthread_cond_timedwait when the last
    # worker finishes; the run must still end promptly (signal instead of broadcast: either main misses
    # the wake-up -> watchdog, or the auditor sleeps out its period -> wall >= 1 s).
    walls=$($TO "$K" --threads 4 --accounts 8 --transfers 2000 --audit --audit-us 1000000 --reps 5 $WD --csv | cut -d, -f8 | sort -g | tail -n1 || true)
    if [[ -n $walls ]] && awk -v w="$walls" 'BEGIN { exit !(w < 0.5) }'; then pass "bank audit ends promptly after the last worker (max wall ${walls}s < 0.5s)"
    else fail "bank audit ends promptly after the last worker" "max wall ${walls:-?}s (lost wake-up of main or auditor?)"; fi

    # T=1 is deterministic: result must match the sequential replay; ordered and naive give the same.
    for o in ordered naive; do
        out=$($TO "$K" --threads 1 --accounts 5 --initial 50 --max-amount 60 --transfers 20000 --lock-order "$o" $WD 2>&1) || true
        if grep -q 'proposals=20000 expected_proposals=20000 .* replay=match .*-> OK$' <<<"$out"; then pass "bank T=1 $o matches sequential replay"
        else fail "bank T=1 $o matches sequential replay" "$out"; fi
    done
    # naive with ONE thread cannot deadlock (no second thread to wait for): it must complete.
    check_csv "bank naive T=1 completes" 1 bank naive 1 $TO "$K" --lock-order naive --threads 1 --accounts 2 --transfers 20000 $WD --csv

    # Human-readable mode.
    out=$($TO "$K" --threads 4 --accounts 8 --initial 250 --transfers 1000 $WD 2>&1) || true
    if grep -q 'sum=2000 expected=2000 min_balance=[0-9]* lowest_ever=[0-9]* ok=[0-9]* rejected=[0-9]* proposals=4000 expected_proposals=4000 snapshots=0 bad_snapshots=0 replay=n/a' <<<"$out" &&
        grep -q -- '-> OK$' <<<"$out"; then pass "bank text output"; else fail "bank text output" "$out"; fi

    # Proposals depend only on (seed, tid, A, M): identical for T=1/T=8, B=1000/B=0 (all rejected),
    # ordered/naive and across reps; different for another seed or another thread.
    dump() { $TO "$K" --dump-proposals "$1" --transfers 3000 --accounts 7 --max-amount 90 $WD "${@:2}" 2>/dev/null | grep '^proposal' | sed 's/^proposal tid=[0-9]* //' | md5sum || true; }
    d_ref=$(dump 0 --threads 1)
    d_t8=$(dump 0 --threads 8)
    d_b0=$(dump 0 --threads 8 --initial 0)
    d_nv=$(dump 0 --threads 1 --lock-order naive)
    d_s2=$(dump 0 --threads 1 --seed 2)
    d_t1=$(dump 1 --threads 2)
    n_lines=$($TO "$K" --dump-proposals 0 --transfers 3000 --accounts 7 --threads 2 $WD | grep -c '^proposal tid=0 ' || true)
    if [[ $n_lines -eq 3000 ]]; then pass "bank dump prints X proposals"; else fail "bank dump prints X proposals" "$n_lines lines"; fi
    if [[ $d_ref == "$d_t8" && $d_ref == "$d_b0" && $d_ref == "$d_nv" ]]; then
        pass "bank proposals reproducible (independent of T, balances/outcome, lock order)"
    else fail "bank proposals reproducible" "$d_ref / $d_t8 / $d_b0 / $d_nv"; fi
    if [[ $d_ref != "$d_s2" && $d_ref != "$d_t1" ]]; then pass "bank proposals differ for another seed / thread"
    else fail "bank proposals differ for another seed / thread"; fi
    bad=$($TO "$K" --dump-proposals 0 --transfers 3000 --accounts 7 --max-amount 90 --threads 1 $WD | awk '
        /^proposal/ { split($4, f, "="); split($5, t, "="); split($6, m, "=");
                      if (f[2] == t[2] || f[2] < 0 || f[2] >= 7 || t[2] < 0 || t[2] >= 7 || m[2] < 1 || m[2] > 90) n++ }
        END { print n + 0 }' || true)
    if [[ $bad -eq 0 ]]; then pass "bank proposals in range (from != to, 1 <= amount <= M)"; else fail "bank proposals in range" "$bad bad"; fi

    # Identical proposals in every rep, different interleavings: the ok count may vary (informational).
    oks=$($TO "$K" --threads 8 --accounts 4 --initial 100 --max-amount 100 --transfers 20000 --reps 5 $WD | sed -n 's/.* ok=\([0-9]*\) .*/\1/p' | tr '\n' ' ' || true)
    info "bank T=8 A=4 B=100 M=100 X=20000, 5 reps with identical proposals: ok counts = $oks(informational)"

    # Watchdog path (detection only): a long ordered run with a tiny timeout must be reported and end
    # with exit 1 within the bound (deterministic way to exercise the code of the deadlock demo).
    rc=0
    out=$(timeout 20 "$K" --threads 2 --transfers 1e9 --deadlock-timeout 0.2 2>&1) || rc=$?
    if [[ $rc -eq 1 ]] && grep -q 'DEADLOCK suspected after 0.200 s: 2 of 2 workers' <<<"$out"; then pass "bank watchdog reports and exits 1"
    else fail "bank watchdog reports and exits 1" "exit $rc: $out"; fi

    # CSV columns: bank,order,T,A,X,b=B;m=M;audit=0|1,rep,...; --reps prints R lines, rep 0..R-1.
    line=$($TO "$K" --threads 3 --accounts 5 --transfers 100 --initial 7 --max-amount 9 --audit $WD --csv 2>&1 || true)
    if [[ $(cut -d, -f1-7,10 <<<"$line") == "bank,ordered,3,5,100,b=7;m=9;audit=1,0,1" ]]; then pass "bank CSV columns"
    else fail "bank CSV columns" "$line"; fi
    reps=$($TO "$K" --threads 2 --transfers 100 --reps 3 --csv | cut -d, -f7 | tr '\n' ' ' || true)
    if [[ $reps == "0 1 2 " ]]; then pass "bank rep column"; else fail "bank rep column" "$reps"; fi

    # CLI contract.
    expect_exit "bank --help"                 0 "$K" --help
    expect_exit "bank accounts=1"             2 "$K" --accounts 1
    expect_exit "bank threads=0"              2 "$K" --threads 0
    expect_exit "bank transfers=0"            2 "$K" --transfers 0
    expect_exit "bank max-amount=0"           2 "$K" --max-amount 0
    expect_exit "bank negative initial"       2 "$K" --initial -1
    expect_exit "bank bad lock order"         2 "$K" --lock-order random
    expect_exit "bank negative timeout"       2 "$K" --deadlock-timeout -1
    expect_exit "bank negative audit-us"      2 "$K" --audit-us -5
    expect_exit "bank dump tid >= T"          2 "$K" --threads 2 --dump-proposals 2
    expect_exit "bank dump with --csv"        2 "$K" --dump-proposals 0 --csv
    expect_exit "bank dump X too large"       2 "$K" --dump-proposals 0 --transfers 1e8
    expect_exit "bank unknown option"         2 "$K" --bogus
    expect_exit "bank missing argument"       2 "$K" --accounts
    expect_exit "bank stray argument"         2 "$K" extra
else
    fail "bank binary missing" "$BIN_DIR/bank (run make)"
fi

# ---------------------------------------------------------------------- A4-A barrier_test ----
# Every run under `timeout`: a barrier that loses a wake-up or mixes up rounds deadlocks -> FAIL (124).
# Round counts: on the development machine (WSL2, 8 CPUs) one mutex/cond barrier crossing costs
# ~50 us (T=2) to ~500 us (T=16) - glibc's own pthread_barrier measured the same in a scratch test -
# so 1e5 rounds are used for n = 1 and n = 2 only. LONG=1 runs 1e5 rounds for every n.
TO_B="timeout ${A4_TIMEOUT:-120}" # A4_TIMEOUT=20 shortens hangs (mutation tests)
P=$(nproc)
if [[ -x $BIN_DIR/barrier_test ]]; then
    BT=$BIN_DIR/barrier_test
    echo "== A4-A barrier_test (P=$P) =="
    for t in 1 2 "$P" $((2 * P)); do
        r=100000
        if [[ ${LONG:-0} != 1 ]]; then
            [[ $t -gt 2 ]] && r=10000
            [[ $t -gt 8 ]] && r=4000
        fi
        check_csv "barrier_test cond n=$t R=$r" 1 barrier_test cond "$t" $TO_B "$BT" --barrier cond --threads "$t" --rounds "$r" --csv
    done
    # Uneven speeds: random work 0..J us before each of the two waits of a round.
    check_csv "barrier_test cond n=4 R=1000 jitter=50us" 1 barrier_test cond 4 $TO_B "$BT" --threads 4 --rounds 1000 --jitter-us 50 --csv
    check_csv "barrier_test cond n=$((P + 1)) R=300 jitter=200us" 1 barrier_test cond $((P + 1)) $TO_B "$BT" --threads $((P + 1)) --rounds 300 --jitter-us 200 --csv
    check_csv "barrier_test cond n=1 R=200 jitter=20us" 1 barrier_test cond 1 $TO_B "$BT" --threads 1 --rounds 200 --jitter-us 20 --csv
    # Simulated spurious wake-ups (an extra thread broadcasts the barrier's cv): `while`, not `if`.
    # U >= 1 (U = 0 is a usage error: the injector would poll, i.e. busy-wait outside A5).
    for tu in "2 1" "4 1" "4 20" "$P 1"; do
        read -r t u <<<"$tu"
        out=$($TO_B "$BT" --threads "$t" --rounds 3000 --spurious-us "$u" 2>&1) && rc=0 || rc=$?
        inj=$(sed -n 's/.* injections=\([0-9]*\) .*/\1/p' <<<"$out")
        if [[ $rc -eq 0 ]] && grep -q -- '-> OK$' <<<"$out" && [[ -n $inj && $inj -gt 0 ]]; then
            pass "barrier_test n=$t R=3000 spurious wake-ups every ${u}us survived ($inj injections)"
        else fail "barrier_test n=$t spurious wake-ups every ${u}us" "exit $rc: $out"; fi
    done
    # Pure barrier rounds (E4a mode) still count exactly one serial thread per round.
    check_csv "barrier_test cond n=4 R=10000 --no-verify" 1 barrier_test cond 4 $TO_B "$BT" --threads 4 --rounds 10000 --no-verify --csv
    out=$($TO_B "$BT" --threads 3 --rounds 1000 2>&1) || true
    if grep -q 'barrier_rounds=2000 serial=2000 errors=0 .*-> OK$' <<<"$out"; then pass "barrier_test text output"; else fail "barrier_test text output" "$out"; fi
    # CSV columns: barrier_test,cond,T,R,J,verify=V;spur=U|off,rep,...
    line=$($TO_B "$BT" --threads 3 --rounds 10 --jitter-us 2 --csv 2>&1 || true)
    if [[ $(cut -d, -f1-7,10 <<<"$line") == "barrier_test,cond,3,10,2,verify=1;spur=off,0,1" ]]; then pass "barrier_test CSV columns"
    else fail "barrier_test CSV columns" "$line"; fi
    line=$($TO_B "$BT" --threads 2 --rounds 10 --no-verify --spurious-us 5 --csv 2>&1 || true)
    if [[ $(cut -d, -f1-7,10 <<<"$line") == "barrier_test,cond,2,10,0,verify=0;spur=5,0,1" ]]; then pass "barrier_test CSV columns (no-verify, spurious)"
    else fail "barrier_test CSV columns (no-verify, spurious)" "$line"; fi
    check_csv "barrier_test --reps 3" 3 barrier_test cond 2 $TO_B "$BT" --threads 2 --rounds 100 --reps 3 --csv
    reps=$($TO_B "$BT" --threads 2 --rounds 10 --reps 3 --csv | cut -d, -f7 | tr '\n' ' ' || true)
    if [[ $reps == "0 1 2 " ]]; then pass "barrier_test rep column"; else fail "barrier_test rep column" "$reps"; fi
    # CLI contract.
    expect_exit "barrier_test --help"           0 "$BT" --help
    expect_exit "barrier_test bad barrier"      2 "$BT" --barrier foo
    expect_exit "barrier_test threads=0"        2 "$BT" --threads 0
    expect_exit "barrier_test rounds=0"         2 "$BT" --rounds 0
    expect_exit "barrier_test negative jitter"  2 "$BT" --jitter-us -1
    expect_exit "barrier_test negative spurious" 2 "$BT" --spurious-us -1
    expect_exit "barrier_test spurious=0 (would poll)" 2 "$BT" --spurious-us 0
    expect_exit "barrier_test spin + spurious"  2 "$BT" --barrier spin --spurious-us 5
    expect_exit "barrier_test unknown option"   2 "$BT" --bogus
    expect_exit "barrier_test missing argument" 2 "$BT" --rounds
    expect_exit "barrier_test stray argument"   2 "$BT" extra
else
    fail "barrier_test binary missing" "$BIN_DIR/barrier_test (run make)"
fi

# ------------------------------------------------------------------------------ A4-B grid ----
if [[ -x $BIN_DIR/grid ]]; then
    G=$BIN_DIR/grid
    echo "== A4-B grid =="
    # Parallel result == sequential reference (max |diff| <= tol), for T in {1, 3, 8, N-2, N+5}:
    # T = N-2 gives one row per thread, T = N+5 gives 7 threads without rows (they still join both barriers).
    for nk in "18 200" "66 40"; do
        read -r n k <<<"$nk"
        for t in 1 3 8 $((n - 2)) $((n + 5)); do
            check_csv "grid cond N=$n K=$k T=$t" 1 grid cond "$t" $TO_B "$G" --barrier cond --size "$n" --iters "$k" --threads "$t" --csv
        done
    done
    check_csv "grid cond N=3 (one inner row) T=4" 1 grid cond 4 $TO_B "$G" --size 3 --iters 10 --threads 4 --csv
    check_csv "grid cond N=257 K=30 T=$P" 1 grid cond "$P" $TO_B "$G" --size 257 --iters 30 --threads "$P" --csv
    check_csv "grid cond N=64 K=31 (odd K) T=5" 1 grid cond 5 $TO_B "$G" --size 64 --iters 31 --threads 5 --csv
    check_csv "grid cond imbalance=4 T=4" 1 grid cond 4 $TO_B "$G" --size 66 --iters 50 --threads 4 --imbalance 4 --csv
    check_csv "grid cond work=200 T=3" 1 grid cond 3 $TO_B "$G" --size 34 --iters 50 --threads 3 --work 200 --csv
    check_csv "grid none (sequential reference) N=66" 1 grid none 1 $TO_B "$G" --barrier none --size 66 --iters 50 --csv
    check_csv "grid none ignores --threads (T column = 1)" 1 grid none 1 $TO_B "$G" --barrier none --threads 8 --size 18 --iters 10 --csv
    check_csv "grid --no-verify" 1 grid cond 4 $TO_B "$G" --size 66 --iters 20 --threads 4 --no-verify --csv
    # Text mode: exact match with the reference, idle threads counted (N=18, T=23 -> 7 idle).
    out=$($TO_B "$G" --size 18 --iters 100 --threads 23 2>&1) || true
    if grep -q 'idle_threads=7 max_abs_diff=0 tol=1e-09 bad_border=0 bad_range=0 .*-> OK$' <<<"$out"; then pass "grid text output (exact match, 7 idle threads)"
    else fail "grid text output" "$out"; fi
    # The parallel checksum must equal the sequential one (same arithmetic per cell).
    cs_seq=$($TO_B "$G" --barrier none --size 40 --iters 77 2>&1 | sed -n 's/.*checksum=\([^ ]*\) .*/\1/p' || true)
    cs_par=$($TO_B "$G" --barrier cond --threads 6 --size 40 --iters 77 2>&1 | sed -n 's/.*checksum=\([^ ]*\) .*/\1/p' || true)
    if [[ -n $cs_seq && $cs_seq == "$cs_par" ]]; then pass "grid checksum parallel == sequential ($cs_seq)"
    else fail "grid checksum parallel == sequential" "seq=${cs_seq:-?} par=${cs_par:-?}"; fi

    # -O2 must not fold away the timed work (min wall of 3 reps; ideal ratios are 10x / 8x / large).
    gmin() { $TO_B "$G" --reps 3 --csv "$@" | cut -d, -f8 | sort -g | head -n1; }
    ratio_test() { # <name> <min-ratio> <small-wall> <big-wall>
        if [[ -n $3 && -n $4 ]] && awk -v a="$3" -v b="$4" -v r="$2" 'BEGIN { exit !(b >= r * a) }'; then pass "$1 (${3}s -> ${4}s)"
        else fail "$1" "${3:-?}s -> ${4:-?}s, expected >= ${2}x - work folded by the compiler?"; fi
    }
    ratio_test "grid time grows with iters (none, N=256, K 50 -> 500)" 3 \
        "$(gmin --barrier none --size 256 --iters 50 || true)" "$(gmin --barrier none --size 256 --iters 500 || true)"
    ratio_test "grid --imbalance really recomputes (cond T=1, F 1 -> 8)" 3 \
        "$(gmin --threads 1 --size 256 --iters 100 || true)" "$(gmin --threads 1 --size 256 --iters 100 --imbalance 8 || true)"
    ratio_test "grid --work adds work (none, N=64, W 0 -> 20000)" 3 \
        "$(gmin --barrier none --size 64 --iters 100 || true)" "$(gmin --barrier none --size 64 --iters 100 --work 20000 || true)"

    # CSV columns: grid,barrier,T,N,K,imb=F;work=W,rep,...
    line=$($TO_B "$G" --barrier cond --threads 3 --size 10 --iters 5 --imbalance 2 --work 7 --csv 2>&1 || true)
    if [[ $(cut -d, -f1-7,10 <<<"$line") == "grid,cond,3,10,5,imb=2;work=7,0,1" ]]; then pass "grid CSV columns"
    else fail "grid CSV columns" "$line"; fi
    check_csv "grid --reps 3" 3 grid cond 2 $TO_B "$G" --threads 2 --size 20 --iters 10 --reps 3 --csv
    reps=$($TO_B "$G" --threads 2 --size 10 --iters 3 --reps 3 --csv | cut -d, -f7 | tr '\n' ' ' || true)
    if [[ $reps == "0 1 2 " ]]; then pass "grid rep column"; else fail "grid rep column" "$reps"; fi
    # CLI contract.
    expect_exit "grid --help"            0 "$G" --help
    expect_exit "grid bad barrier"       2 "$G" --barrier foo
    expect_exit "grid threads=0"         2 "$G" --threads 0
    expect_exit "grid size=2"            2 "$G" --size 2
    expect_exit "grid size too large"    2 "$G" --size 100000
    expect_exit "grid iters=0"           2 "$G" --iters 0
    expect_exit "grid imbalance=0"       2 "$G" --imbalance 0
    expect_exit "grid negative work"     2 "$G" --work -1
    expect_exit "grid negative tol"      2 "$G" --tol -1
    expect_exit "grid tol not a number"  2 "$G" --tol abc
    expect_exit "grid unknown option"    2 "$G" --bogus
    expect_exit "grid missing argument"  2 "$G" --size
    expect_exit "grid stray argument"    2 "$G" extra
else
    fail "grid binary missing" "$BIN_DIR/grid (run make)"
fi

# ------------------------------------------------------------- A5-B spin barrier (+ grid) ----
# Same checks as A4, with --barrier spin. Spinning with more threads than CPUs (or on one CPU) costs
# about one scheduler time slice (~5 ms here) per barrier crossing: the spinners occupy the CPUs that
# the descheduled last arriver needs. Oversubscribed and `taskset -c 0` runs are therefore tiny
# (that slowdown is experiment E5's finding, not a test failure); everything runs under `timeout`.
# LONG=1 uses 1e5 rounds for n <= P and 1000 rounds for n = 2P.
if [[ -x $BIN_DIR/barrier_test && -x $BIN_DIR/grid ]]; then
    BT=$BIN_DIR/barrier_test
    G=$BIN_DIR/grid
    echo "== A5-B spin barrier (P=$P) =="
    for t in 1 2 "$P" $((2 * P)); do
        r=100000
        if [[ $t -gt $P ]]; then r=50; [[ ${LONG:-0} == 1 ]] && r=1000
        elif [[ ${LONG:-0} != 1 && $t -gt 2 ]]; then r=10000; fi
        check_csv "barrier_test spin n=$t R=$r" 1 barrier_test spin "$t" $TO_B "$BT" --barrier spin --threads "$t" --rounds "$r" --csv
    done
    check_csv "barrier_test spin n=4 R=1000 jitter=50us" 1 barrier_test spin 4 $TO_B "$BT" --barrier spin --threads 4 --rounds 1000 --jitter-us 50 --csv
    check_csv "barrier_test spin n=$((P + 1)) R=30 jitter=200us" 1 barrier_test spin $((P + 1)) $TO_B "$BT" --barrier spin --threads $((P + 1)) --rounds 30 --jitter-us 200 --csv
    check_csv "barrier_test spin n=1 R=200 jitter=20us" 1 barrier_test spin 1 $TO_B "$BT" --barrier spin --threads 1 --rounds 200 --jitter-us 20 --csv
    check_csv "barrier_test spin n=4 R=10000 --no-verify" 1 barrier_test spin 4 $TO_B "$BT" --barrier spin --threads 4 --rounds 10000 --no-verify --csv
    out=$($TO_B "$BT" --barrier spin --threads 3 --rounds 1000 2>&1) || true
    if grep -q 'barrier=spin .*barrier_rounds=2000 serial=2000 errors=0 .*-> OK$' <<<"$out"; then pass "barrier_test spin text output"; else fail "barrier_test spin text output" "$out"; fi
    line=$($TO_B "$BT" --barrier spin --threads 3 --rounds 10 --jitter-us 2 --csv 2>&1 || true)
    if [[ $(cut -d, -f1-7,10 <<<"$line") == "barrier_test,spin,3,10,2,verify=1;spur=off,0,1" ]]; then pass "barrier_test spin CSV columns"
    else fail "barrier_test spin CSV columns" "$line"; fi
    check_csv "barrier_test spin --reps 3" 3 barrier_test spin 2 $TO_B "$BT" --barrier spin --threads 2 --rounds 100 --reps 3 --csv

    # Grid with the spin barrier == sequential reference, T in {1, 3, 8, N-2, N+5} (N+5: 7 idle threads).
    for nk in "18 200" "66 40"; do
        read -r n k <<<"$nk"
        for t in 1 3 8 $((n - 2)) $((n + 5)); do
            kk=$k
            [[ $t -gt $P ]] && kk=10 # oversubscribed: ~5 ms per crossing, keep it short
            check_csv "grid spin N=$n K=$kk T=$t" 1 grid spin "$t" $TO_B "$G" --barrier spin --size "$n" --iters "$kk" --threads "$t" --csv
        done
    done
    check_csv "grid spin N=3 (one inner row) T=4" 1 grid spin 4 $TO_B "$G" --barrier spin --size 3 --iters 10 --threads 4 --csv
    check_csv "grid spin N=257 K=30 T=$P" 1 grid spin "$P" $TO_B "$G" --barrier spin --size 257 --iters 30 --threads "$P" --csv
    check_csv "grid spin N=64 K=31 (odd K) T=5" 1 grid spin 5 $TO_B "$G" --barrier spin --size 64 --iters 31 --threads 5 --csv
    check_csv "grid spin imbalance=4 T=4" 1 grid spin 4 $TO_B "$G" --barrier spin --size 66 --iters 50 --threads 4 --imbalance 4 --csv
    check_csv "grid spin work=200 T=3" 1 grid spin 3 $TO_B "$G" --barrier spin --size 34 --iters 50 --threads 3 --work 200 --csv
    out=$($TO_B "$G" --barrier spin --size 18 --iters 10 --threads 23 2>&1) || true
    if grep -q 'barrier=spin .*idle_threads=7 max_abs_diff=0 tol=1e-09 bad_border=0 bad_range=0 .*-> OK$' <<<"$out"; then pass "grid spin text output (exact match, 7 idle threads)"
    else fail "grid spin text output" "$out"; fi
    cs_seq=$($TO_B "$G" --barrier none --size 40 --iters 77 2>&1 | sed -n 's/.*checksum=\([^ ]*\) .*/\1/p' || true)
    cs_spin=$($TO_B "$G" --barrier spin --threads 6 --size 40 --iters 77 2>&1 | sed -n 's/.*checksum=\([^ ]*\) .*/\1/p' || true)
    if [[ -n $cs_seq && $cs_seq == "$cs_spin" ]]; then pass "grid checksum spin == sequential ($cs_seq)"
    else fail "grid checksum spin == sequential" "seq=${cs_seq:-?} spin=${cs_spin:-?}"; fi
    line=$($TO_B "$G" --barrier spin --threads 3 --size 10 --iters 5 --imbalance 2 --work 7 --csv 2>&1 || true)
    if [[ $(cut -d, -f1-7,10 <<<"$line") == "grid,spin,3,10,5,imb=2;work=7,0,1" ]]; then pass "grid spin CSV columns"
    else fail "grid spin CSV columns" "$line"; fi
    check_csv "grid spin --reps 3" 3 grid spin 2 $TO_B "$G" --barrier spin --threads 2 --size 20 --iters 10 --reps 3 --csv

    # One CPU for everybody (worst case for spinning): must still be correct, just slow.
    if command -v taskset >/dev/null; then
        check_csv "barrier_test spin n=4 R=20 on one CPU (taskset -c 0)" 1 barrier_test spin 4 $TO_B taskset -c 0 "$BT" --barrier spin --threads 4 --rounds 20 --csv
        check_csv "grid spin T=3 K=10 on one CPU (taskset -c 0)" 1 grid spin 3 $TO_B taskset -c 0 "$G" --barrier spin --threads 3 --size 18 --iters 10 --csv
    else
        info "taskset not available - single-CPU spin runs skipped"
    fi
else
    fail "barrier_test/grid binary missing" "$BIN_DIR (run make)"
fi

echo "== summary: $passes passed, $fails failed =="
[[ $fails -eq 0 ]]
