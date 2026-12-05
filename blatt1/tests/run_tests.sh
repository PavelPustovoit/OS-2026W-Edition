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

echo "== summary: $passes passed, $fails failed =="
[[ $fails -eq 0 ]]
