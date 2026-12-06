#!/usr/bin/env bash
# Race detectors and leak checks.
#   bash tests/run_sanitizers.sh tsan       ThreadSanitizer (build/tsan, needs `make tsan`)
#   bash tests/run_sanitizers.sh valgrind   memcheck + helgrind + drd (build/debug, needs `make debug`)
#   bash tests/run_sanitizers.sh all        both
# Prints PASS/FAIL/INFO per case, exits non-zero if any case failed.
# The A1 `race` variant is the only intended data race in the programs: TSan MUST report it (that
# shows the tool works); it is not counted as a failure. tests/bb_race_control.c is a test-only
# negative control for A2 (intended unlocked read of the buffer's fields) that every tool must flag;
# tests/bank_race_control.c does the same for A3 (unlocked read of the balances). For A3 the naive
# lock order with ONE thread (cannot deadlock, but locks 0->1 and 1->0) is the negative control of
# the lock-order checkers: TSan (lock-order-inversion) and Helgrind (lock order violated) must flag it,
# and must stay silent for the ordered strategy, including the auditor that holds all locks.
# For A4 tests/grid_race_control.c (grid loop WITHOUT barrier #2) is the negative control.
# For A5 tests/spin_race_control.c runs one harness with the real spin barrier / spinlock (TSan must be
# silent) and with relaxed-only copies (TSan must report the race). Helgrind and DRD do not model C11
# atomics (they report false positives on every acquire/release hand-over), so the spin paths are
# checked with TSan only; memcheck still runs on them (leaks, invalid accesses).
# Spin runs with more threads than CPUs cost about one scheduler time slice per barrier crossing (the
# spinners occupy the CPUs the last arriver needs), under TSan even more: those runs are kept tiny.
set -euo pipefail

cd "$(dirname "$0")/.."
MODE=${1:-all}
TSAN_DIR=${TSAN_DIR:-build/tsan}
DEBUG_DIR=${DEBUG_DIR:-build/debug}
RUNS=${RUNS:-3}
# Helgrind-only suppression of a glibc false positive (pthread_cond_timedwait timeout path, review A3 F1).
HG_SUPP=${HG_SUPP:-tests/helgrind.supp}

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
# build_control <tsan|debug> [name module] -> default: bb_race_control with bounded_buffer;
# `build_control <mode> bank_race_control accounts` builds the A3 control.
build_control() {
    local mode=$1 name=${2:-bb_race_control} module=${3:-bounded_buffer} flags
    if [[ $mode == tsan ]]; then flags="-O1 -g -fsanitize=thread -fno-omit-frame-pointer"; else flags="-O0 -g"; fi
    # shellcheck disable=SC2086
    $CC $BASE_CFLAGS $flags "tests/$name.c" "src/$module.c" src/common.c \
        -o "$CTRL_DIR/${name}_$mode" -pthread >&2
    echo "$CTRL_DIR/${name}_$mode"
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
    [[ $tool == helgrind ]] && extra=(--suppressions="$HG_SUPP")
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
    [[ $tool == helgrind ]] && extra=(--suppressions="$HG_SUPP")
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
    [[ $tool == helgrind ]] && extra=(--suppressions="$HG_SUPP")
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

    if [[ -x $TSAN_DIR/bank ]]; then
        # TSan's deadlock detector supports at most 64 simultaneously held mutexes per thread, and the
        # auditor holds all A of them: audit runs use A <= 32; the A=200 run disables only that detector.
        for t in 2 8; do
            for a in 2 16; do
                tsan_ok "bank ordered T=$t A=$a" bank --threads "$t" --accounts "$a" --initial 100 --max-amount 100 --transfers 5000
            done
            tsan_ok "bank ordered T=$t A=16 audit" bank --threads "$t" --accounts 16 --transfers 3000 --audit --audit-us 0
        done
        tsan_ok "bank ordered T=1 (replay)" bank --threads 1 --accounts 5 --transfers 5000
        TSAN_OPTIONS="$TSAN_OPTIONS detect_deadlocks=0" tsan_ok "bank ordered T=4 A=200 audit (detect_deadlocks=0)" \
            bank --threads 4 --accounts 200 --transfers 3000 --audit --audit-us 100
        # Negative control 1: naive lock order with T=1 -> TSan must report the lock-order inversion.
        rc=0
        TSAN_OPTIONS="halt_on_error=0 exitcode=66" $SETARCH "$TSAN_DIR/bank" --lock-order naive --threads 1 --accounts 2 --transfers 1000 >"$LOG" 2>&1 || rc=$?
        if grep -q 'WARNING: ThreadSanitizer: lock-order-inversion' "$LOG"; then
            pass "tsan detects the lock-order inversion of bank --lock-order naive (exit $rc expected 66)"
        else
            fail "tsan did not detect the lock-order inversion of bank naive" "exit $rc"
        fi
        # Negative control 2: unlocked read of the balances (tests/bank_race_control.c).
        ctrl=$(build_control tsan bank_race_control accounts)
        rc=0
        TSAN_OPTIONS="halt_on_error=0 exitcode=66" $SETARCH "$ctrl" >"$LOG" 2>&1 || rc=$?
        if grep -q 'WARNING: ThreadSanitizer: data race' "$LOG"; then
            pass "tsan detects the intended race in bank_race_control (exit $rc expected 66)"
        else
            fail "tsan did not detect the intended race in bank_race_control" "exit $rc"
        fi
    else
        fail "tsan bank binary missing" "run make tsan"
    fi
    if [[ -x $TSAN_DIR/barrier_test && -x $TSAN_DIR/grid ]]; then
        for t in 1 2 4 8; do
            tsan_ok "barrier_test cond n=$t" barrier_test --threads "$t" --rounds 2000
        done
        tsan_ok "barrier_test cond n=5 jitter=20us" barrier_test --threads 5 --rounds 200 --jitter-us 20
        tsan_ok "barrier_test cond n=4 spurious" barrier_test --threads 4 --rounds 1000 --spurious-us 1
        tsan_ok "barrier_test cond n=4 --no-verify" barrier_test --threads 4 --rounds 2000 --no-verify
        # Grid: T in {1, 3, 8, N-2, N+5} (N=18: 16 = one row each, 23 = 7 idle threads).
        for t in 1 3 8 16 23; do
            tsan_ok "grid cond N=18 T=$t" grid --size 18 --iters 50 --threads "$t"
        done
        tsan_ok "grid cond N=66 T=4 imbalance=3 work=50" grid --size 66 --iters 20 --threads 4 --imbalance 3 --work 50
        tsan_ok "grid none" grid --barrier none --size 34 --iters 20
        # A5-B: spin barrier (TSan models the acquire/release atomics). n <= P, plus one small
        # oversubscribed run (P+1 threads).
        P=$(nproc)
        for t in 1 2 4 "$P"; do
            tsan_ok "barrier_test spin n=$t" barrier_test --barrier spin --threads "$t" --rounds 2000
        done
        tsan_ok "barrier_test spin n=$((P + 1)) (oversubscribed)" barrier_test --barrier spin --threads $((P + 1)) --rounds 20
        tsan_ok "barrier_test spin n=4 jitter=20us" barrier_test --barrier spin --threads 4 --rounds 200 --jitter-us 20
        tsan_ok "barrier_test spin n=4 --no-verify" barrier_test --barrier spin --threads 4 --rounds 2000 --no-verify
        for t in 1 3 8; do
            tsan_ok "grid spin N=18 T=$t" grid --barrier spin --size 18 --iters 50 --threads "$t"
        done
        tsan_ok "grid spin N=18 T=23 (7 idle, oversubscribed)" grid --barrier spin --size 18 --iters 5 --threads 23
        tsan_ok "grid spin N=66 T=4 imbalance=3 work=50" grid --barrier spin --size 66 --iters 20 --threads 4 --imbalance 3 --work 50
        # Negative control: grid loop without barrier #2 (tests/grid_race_control.c) -> race on cur/grids.
        ctrl=$(build_control tsan grid_race_control barrier)
        rc=0
        TSAN_OPTIONS="halt_on_error=0 exitcode=66" $SETARCH "$ctrl" >"$LOG" 2>&1 || rc=$?
        if grep -q 'WARNING: ThreadSanitizer: data race' "$LOG"; then
            pass "tsan detects the intended race in grid_race_control (missing barrier #2; exit $rc expected 66)"
        else
            fail "tsan did not detect the intended race in grid_race_control" "exit $rc"
        fi
        # A5 controls (tests/spin_race_control.c): real primitive -> clean, relaxed-only copy -> race.
        ctrl="$CTRL_DIR/spin_race_control_tsan"
        # shellcheck disable=SC2086
        $CC $BASE_CFLAGS -O1 -g -fsanitize=thread -fno-omit-frame-pointer tests/spin_race_control.c \
            src/spin_barrier.c src/spinlock.c src/common.c -o "$ctrl" -pthread
        for prim in barrier lock; do
            rc=0
            $SETARCH "$ctrl" "$prim-real" >"$LOG" 2>&1 || rc=$?
            if [[ $rc -eq 0 ]] && ! grep -q 'WARNING: ThreadSanitizer' "$LOG"; then
                pass "tsan spin_race_control $prim-real (real primitive) is clean"
            else
                fail "tsan spin_race_control $prim-real" "exit $rc: $(grep -m1 -E 'WARNING|FATAL|error' "$LOG" || true)"
            fi
            rc=0
            TSAN_OPTIONS="halt_on_error=0 exitcode=66" $SETARCH "$ctrl" "$prim-relaxed" >"$LOG" 2>&1 || rc=$?
            if grep -q 'WARNING: ThreadSanitizer: data race' "$LOG"; then
                pass "tsan detects the intended race in spin_race_control $prim-relaxed (exit $rc expected 66)"
            else
                fail "tsan did not detect the intended race in spin_race_control $prim-relaxed" "exit $rc"
            fi
        done
    else
        fail "tsan barrier_test/grid binary missing" "run make tsan"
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

    if [[ -x $DEBUG_DIR/bank ]]; then
        valgrind_ok memcheck "bank T=4 audit reps=2" bank --threads 4 --accounts 8 --transfers 500 --audit --reps 2
        valgrind_ok memcheck "bank T=1 dump" bank --threads 1 --accounts 3 --transfers 200 --dump-proposals 0
        ctrl=$(build_control debug bank_race_control accounts)
        for tool in helgrind drd; do
            valgrind_ok "$tool" "bank T=4 A=4 tight" bank --threads 4 --accounts 4 --initial 100 --max-amount 100 --transfers 500
            valgrind_ok "$tool" "bank T=3 A=16 audit" bank --threads 3 --accounts 16 --transfers 300 --audit --audit-us 0
            valgrind_must_report_bin "$tool" "bank_race_control" "$ctrl"
        done
        # Negative control of Helgrind's lock-order checker: naive order with ONE thread (cannot
        # deadlock, but takes 0->1 and 1->0). DRD has no lock-order checker, so it must stay clean.
        rc=0
        valgrind --tool=helgrind --error-exitcode=9 --suppressions="$HG_SUPP" "$DEBUG_DIR/bank" --lock-order naive --threads 1 --accounts 2 --transfers 300 >"$LOG" 2>&1 || rc=$?
        if [[ $rc -eq 9 ]] && grep -q 'lock order .* violated' "$LOG"; then
            pass "helgrind detects the lock-order violation of bank --lock-order naive"
        else
            fail "helgrind did not detect the lock-order violation of bank naive" "exit $rc"
        fi
        valgrind_ok drd "bank T=1 naive (no deadlock possible)" bank --lock-order naive --threads 1 --accounts 2 --transfers 300
    else
        fail "debug bank binary missing" "run make debug"
    fi
    if [[ -x $DEBUG_DIR/barrier_test && -x $DEBUG_DIR/grid ]]; then
        valgrind_ok memcheck "barrier_test n=4 reps=2" barrier_test --threads 4 --rounds 300 --reps 2
        valgrind_ok memcheck "barrier_test n=3 spurious" barrier_test --threads 3 --rounds 200 --spurious-us 1
        # A5 spin paths: memcheck only (helgrind/drd do not model C11 atomics, see the header; TSan covers them).
        valgrind_ok memcheck "barrier_test spin n=3 reps=2" barrier_test --barrier spin --threads 3 --rounds 100 --reps 2
        valgrind_ok memcheck "grid spin T=3 N=10 reps=2" grid --barrier spin --threads 3 --size 10 --iters 10 --reps 2
        info "helgrind/drd skip barrier_test/grid --barrier spin (they do not model C11 atomics -> false positives; TSan covers it)"
        valgrind_ok memcheck "grid cond T=7 N=10 reps=2" grid --threads 7 --size 10 --iters 20 --reps 2
        valgrind_ok memcheck "grid none" grid --barrier none --size 20 --iters 10
        ctrl=$(build_control debug grid_race_control barrier)
        for tool in helgrind drd; do
            valgrind_ok "$tool" "barrier_test n=4" barrier_test --threads 4 --rounds 300
            valgrind_ok "$tool" "barrier_test n=3 jitter" barrier_test --threads 3 --rounds 100 --jitter-us 20
            valgrind_ok "$tool" "barrier_test n=3 spurious" barrier_test --threads 3 --rounds 200 --spurious-us 10
            valgrind_ok "$tool" "grid T=3 N=18" grid --threads 3 --size 18 --iters 20
            valgrind_ok "$tool" "grid T=20 N=18 (4 idle)" grid --threads 20 --size 18 --iters 10
            valgrind_must_report_bin "$tool" "grid_race_control (missing barrier #2)" "$ctrl"
        done
    else
        fail "debug barrier_test/grid binary missing" "run make debug"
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
