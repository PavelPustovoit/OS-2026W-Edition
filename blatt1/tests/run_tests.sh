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

echo "== summary: $passes passed, $fails failed =="
[[ $fails -eq 0 ]]
