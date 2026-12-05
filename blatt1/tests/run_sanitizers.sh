#!/usr/bin/env bash
# Race detectors and leak checks.
#   bash tests/run_sanitizers.sh tsan       ThreadSanitizer (build/tsan, needs `make tsan`)
#   bash tests/run_sanitizers.sh valgrind   memcheck + helgrind + drd (build/debug, needs `make debug`)
#   bash tests/run_sanitizers.sh all        both
# Prints PASS/FAIL/INFO per case, exits non-zero if any case failed.
# The A1 `race` variant is the only intended data race in the programs: TSan MUST report it (that
# shows the tool works); it is not counted as a failure. tests/bb_race_control.c is a test-only
# negative control for A2 (intended unlocked read of the buffer's fields) that every tool must flag.
set -euo pipefail

cd "$(dirname "$0")/.."
MODE=${1:-all}
TSAN_DIR=${TSAN_DIR:-build/tsan}
DEBUG_DIR=${DEBUG_DIR:-build/debug}
RUNS=${RUNS:-3}

# TSan aborts with "unexpected memory mapping" on kernels with high ASLR entropy (WSL2 6.x).
# setarch -R disables ASLR for the TSan process only.
SETARCH=${SETARCH:-setarch $(uname -m) -R}
export TSAN_OPTIONS=${TSAN_OPTIONS:-"halt_on_error=1 second_deadlock_stack=1 exitcode=66"}

passes=0
fails=0
pass() { echo "PASS $1"; passes=$((passes + 1)); }
fail() { echo "FAIL $1${2:+ ($2)}"; fails=$((fails + 1)); }
info() { echo "INFO $1"; }
LOG=$(mktemp)
CTRL_DIR=$(mktemp -d)
trap 'rm -f "$LOG"; rm -rf "$CTRL_DIR"' EXIT

# Negative control for A2 (tests/bb_race_control.c): an INTENDED unlocked read of the buffer's fields.
# build_control <tsan|debug> -> prints the path of the binary (built with the same flags as `make`).
CC=${CC:-gcc}
BASE_CFLAGS="-std=c11 -Wall -Wextra -Wpedantic -Werror -pthread -D_POSIX_C_SOURCE=200809L"
build_control() {
    local mode=$1 flags
    if [[ $mode == tsan ]]; then flags="-O1 -g -fsanitize=thread -fno-omit-frame-pointer"; else flags="-O0 -g"; fi
    # shellcheck disable=SC2086
    $CC $BASE_CFLAGS $flags tests/bb_race_control.c src/bounded_buffer.c src/common.c \
        -o "$CTRL_DIR/bb_race_control_$mode" -pthread >&2
    echo "$CTRL_DIR/bb_race_control_$mode"
}

# tsan_ok <name> <prog> <args...>: RUNS clean runs required.
tsan_ok() {
    local name=$1 prog=$2; shift 2
    local i rc
    for ((i = 1; i <= RUNS; i++)); do
        rc=0
        $SETARCH "$TSAN_DIR/$prog" "$@" >"$LOG" 2>&1 || rc=$?
        if [[ $rc -ne 0 ]] || grep -q 'WARNING: ThreadSanitizer' "$LOG"; then
            fail "tsan $name (run $i)" "exit $rc: $(grep -m1 -E 'WARNING|FATAL|error' "$LOG" || true)"
            return
        fi
    done
    pass "tsan $name (${RUNS}x)"
}

# valgrind_must_report <tool> <name> <prog> <args...>: negative control, the tool MUST find a race.
valgrind_must_report() {
    local tool=$1 name=$2 prog=$3; shift 3
    local extra=() rc=0
    [[ $tool == drd ]] && extra=(--check-stack-var=yes)
    valgrind --tool="$tool" --error-exitcode=9 "${extra[@]}" "$DEBUG_DIR/$prog" "$@" >"$LOG" 2>&1 || rc=$?
    if [[ $rc -eq 9 ]] && grep -qE 'Possible data race|Conflicting (load|store)' "$LOG"; then
        pass "$tool detects the intended race in $name"
    else
        fail "$tool did not detect the intended race in $name" "exit $rc"
    fi
}

# valgrind_must_report_bin <tool> <name> <binary>: like valgrind_must_report, for a binary outside DEBUG_DIR.
valgrind_must_report_bin() {
    local tool=$1 name=$2 bin=$3
    local extra=() rc=0
    [[ $tool == drd ]] && extra=(--check-stack-var=yes)
    valgrind --tool="$tool" --error-exitcode=9 "${extra[@]}" "$bin" >"$LOG" 2>&1 || rc=$?
    if [[ $rc -eq 9 ]] && grep -qE 'Possible data race|Conflicting (load|store)' "$LOG"; then
        pass "$tool detects the intended race in $name"
    else
        fail "$tool did not detect the intended race in $name" "exit $rc"
    fi
}

# valgrind_ok <tool> <name> <prog> <args...>
valgrind_ok() {
    local tool=$1 name=$2 prog=$3; shift 3
    local extra=() rc=0
    [[ $tool == memcheck ]] && extra=(--leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all)
    # DRD ignores stack variables by default; the shared state of counter lives on main's stack.
    [[ $tool == drd ]] && extra=(--check-stack-var=yes)
    valgrind --tool="$tool" --error-exitcode=9 "${extra[@]}" "$DEBUG_DIR/$prog" "$@" >"$LOG" 2>&1 || rc=$?
    if [[ $rc -eq 0 ]]; then pass "$tool $name"; else fail "$tool $name" "exit $rc: $(grep -m1 -E 'ERROR SUMMARY|Possible data race|Conflicting' "$LOG" || true)"; fi
}

run_tsan() {
    echo "== ThreadSanitizer ($TSAN_DIR, via: $SETARCH) =="
    if [[ -x $TSAN_DIR/counter ]]; then
        for v in mutex local spin; do
            for t in 2 8; do
                tsan_ok "counter $v T=$t" counter --variant "$v" --threads "$t" --n 20000
            done
        done
        # Intended race: TSan must flag it (halt_on_error off so the demo runs to the end).
        rc=0
        TSAN_OPTIONS="halt_on_error=0 exitcode=66" $SETARCH "$TSAN_DIR/counter" --variant race --threads 4 --n 10000 >"$LOG" 2>&1 || rc=$?
        if grep -q 'WARNING: ThreadSanitizer: data race' "$LOG"; then
            pass "tsan detects the intended race in counter --variant race (exit $rc expected 66)"
        else
            fail "tsan did not detect the intended race" "exit $rc"
        fi
    else
        fail "tsan counter binary missing" "run make tsan"
    fi

    if [[ -x $TSAN_DIR/buffer ]]; then
        tsan_ok "buffer --selftest" buffer --selftest
        for c in 1 16; do
            for pk in "1 1" "4 4" "8 2" "2 8"; do
                read -r p k <<<"$pk"
                tsan_ok "buffer C=$c P=$p K=$k" buffer --capacity "$c" --producers "$p" --consumers "$k" --items 1000
            done
        done
        tsan_ok "buffer C=2 P=4 K=4 jitter=20us" buffer --capacity 2 --producers 4 --consumers 4 --items 300 --jitter-us 20
        # Negative control: TSan must flag the intended unlocked read in tests/bb_race_control.c.
        ctrl=$(build_control tsan)
        rc=0
        TSAN_OPTIONS="halt_on_error=0 exitcode=66" $SETARCH "$ctrl" >"$LOG" 2>&1 || rc=$?
        if grep -q 'WARNING: ThreadSanitizer: data race' "$LOG"; then
            pass "tsan detects the intended race in bb_race_control (exit $rc expected 66)"
        else
            fail "tsan did not detect the intended race in bb_race_control" "exit $rc"
        fi
    else
        fail "tsan buffer binary missing" "run make tsan"
    fi
}

run_valgrind() {
    echo "== valgrind ($DEBUG_DIR) =="
    if ! command -v valgrind >/dev/null; then
        info "valgrind not installed (sudo apt install valgrind) - skipped"
        return
    fi
    if [[ -x $DEBUG_DIR/counter ]]; then
        for v in mutex local spin race; do
            valgrind_ok memcheck "counter $v" counter --variant "$v" --threads 4 --n 2000
        done
        for tool in helgrind drd; do
            for v in mutex local; do
                valgrind_ok "$tool" "counter $v" counter --variant "$v" --threads 4 --n 2000
            done
            # Negative control: shows the tool really inspects the shared counter state.
            valgrind_must_report "$tool" "counter race" counter --variant race --threads 4 --n 2000
        done
        info "helgrind/drd skip counter spin (they do not model C11 atomics -> false positives; TSan covers it)"
    else
        fail "debug counter binary missing" "run make debug"
    fi

    if [[ -x $DEBUG_DIR/buffer ]]; then
        valgrind_ok memcheck "buffer --selftest" buffer --selftest
        valgrind_ok memcheck "buffer C=1 P=4 K=4" buffer --capacity 1 --producers 4 --consumers 4 --items 300
        valgrind_ok memcheck "buffer C=2 P=1 K=8 reps=2" buffer --capacity 2 --producers 1 --consumers 8 --items 300 --reps 2
        ctrl=$(build_control debug)
        for tool in helgrind drd; do
            valgrind_ok "$tool" "buffer C=1 P=4 K=4" buffer --capacity 1 --producers 4 --consumers 4 --items 200
            valgrind_ok "$tool" "buffer C=4 P=2 K=3 jitter=20us" buffer --capacity 4 --producers 2 --consumers 3 --items 100 --jitter-us 20
            valgrind_ok "$tool" "buffer --selftest" buffer --selftest
            # Negative control: unlocked read of bb.count (main's stack) and bb.buf[0] (heap).
            valgrind_must_report_bin "$tool" "bb_race_control" "$ctrl"
        done
    else
        fail "debug buffer binary missing" "run make debug"
    fi
}

case $MODE in
    tsan) run_tsan ;;
    valgrind) run_valgrind ;;
    all) run_tsan; run_valgrind ;;
    *) echo "usage: $0 [tsan|valgrind|all]" >&2; exit 2 ;;
esac

echo "== summary: $passes passed, $fails failed =="
[[ $fails -eq 0 ]]
