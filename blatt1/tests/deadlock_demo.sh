#!/usr/bin/env bash
# A3 deadlock demo (EXPERIMENTS.md E3d/E3e). NOT part of `make test`: the outcome is nondeterministic.
#
#   bash tests/deadlock_demo.sh                 RUNS=10 naive runs + RUNS ordered control runs
#   RUNS=5 TIMEOUT_S=3 bash tests/deadlock_demo.sh
#   BT_LOG=results/logs/deadlock_bt.txt bash tests/deadlock_demo.sh   additionally saves a gdb
#                                               `thread apply all bt` of one deadlocked process
#
# Setup: A=2 accounts, T=2 threads, X=1e6 transfers, --lock-order naive (lock `from`, then `to`).
# Thread 1 doing 0->1 holds 0 and waits for 1 while thread 2 doing 1->0 holds 1 and waits for 0:
# circular wait. The program's watchdog (--deadlock-timeout S, DETECTION ONLY) reports
# "DEADLOCK suspected" and exits 1. Every run is additionally bounded by `timeout`, so this script
# can never hang. The control runs use the ordered strategy and must all complete.
set -euo pipefail

cd "$(dirname "$0")/.."
BIN=${BIN:-build/release/bank}
RUNS=${RUNS:-10}
TIMEOUT_S=${TIMEOUT_S:-5}
HARD=$((${TIMEOUT_S%.*} + 30)) # hard bound per process (s)
ARGS=(--accounts 2 --threads 2 --transfers 1000000)

[[ -x $BIN ]] || { echo "FAIL $BIN missing (run make)"; exit 1; }
passes=0
fails=0
pass() { echo "PASS $1"; passes=$((passes + 1)); }
fail() { echo "FAIL $1${2:+ ($2)}"; fails=$((fails + 1)); }
LOG=$(mktemp)
trap 'rm -f "$LOG"' EXIT

echo "== naive lock order: A=2 T=2 X=1e6, watchdog ${TIMEOUT_S}s, $RUNS runs =="
hits=0 completed=0 hung=0
for ((i = 1; i <= RUNS; i++)); do
    rc=0
    t0=$(date +%s.%N)
    timeout "$HARD" "$BIN" "${ARGS[@]}" --lock-order naive --deadlock-timeout "$TIMEOUT_S" --seed "$i" >"$LOG" 2>&1 || rc=$?
    t1=$(date +%s.%N)
    secs=$(awk -v a="$t0" -v b="$t1" 'BEGIN { printf "%.2f", b - a }')
    if [[ $rc -eq 1 ]] && grep -q 'DEADLOCK suspected' "$LOG"; then
        hits=$((hits + 1))
        echo "run $i: DEADLOCK detected (process time ${secs}s incl. ${TIMEOUT_S}s watchdog); $(grep -c 'LOCKED at this instant' "$LOG") of 2 accounts locked"
    elif [[ $rc -eq 0 ]]; then
        completed=$((completed + 1))
        echo "run $i: completed without deadlock (${secs}s): $(tail -n1 "$LOG")"
    else
        hung=$((hung + 1))
        echo "run $i: unexpected exit $rc: $(head -n1 "$LOG")"
    fi
done
echo "INFO naive deadlock hit rate: $hits/$RUNS (completed: $completed, other: $hung)"
if [[ $hits -ge 1 ]]; then pass "naive lock order deadlocked and was detected ($hits/$RUNS)"
else fail "naive lock order never deadlocked in $RUNS runs" "increase RUNS"; fi
if [[ $hung -eq 0 ]]; then pass "every naive run ended (watchdog or completion), none hit the hard timeout"
else fail "some naive runs ended unexpectedly" "$hung"; fi

echo "== control: ordered lock order, same setup, $RUNS runs =="
ok=0
for ((i = 1; i <= RUNS; i++)); do
    rc=0
    timeout "$HARD" "$BIN" "${ARGS[@]}" --lock-order ordered --deadlock-timeout "$((HARD - 5))" --seed "$i" >"$LOG" 2>&1 || rc=$?
    if [[ $rc -eq 0 ]] && grep -q -- '-> OK$' "$LOG"; then ok=$((ok + 1)); else echo "run $i: exit $rc: $(head -n2 "$LOG")"; fi
done
if [[ $ok -eq $RUNS ]]; then pass "ordered control: $ok/$RUNS completed, all checks OK"
else fail "ordered control" "$ok/$RUNS completed"; fi

# Optional evidence: gdb backtraces of a deadlocked process. The demo runs as a CHILD of gdb (watchdog
# off), because Yama ptrace_scope=1 forbids attaching to a non-child. After TIMEOUT_S seconds the
# script sends SIGUSR1 to the demo process; gdb stops it, prints all backtraces and kills it.
# A debug build (BT_BIN) gives file:line in the frames.
if [[ -n ${BT_LOG:-} ]]; then
    BT_BIN=${BT_BIN:-build/debug/bank}
    [[ -x $BT_BIN ]] || BT_BIN=$BIN
    if ! command -v gdb >/dev/null; then
        echo "INFO gdb not installed - no backtrace"
    else
        mkdir -p "$(dirname "$BT_LOG")"
        timeout "$HARD" gdb -batch -ex 'set startup-with-shell off' -ex 'handle SIGUSR1 stop print nopass' \
            -ex run -ex 'thread apply all bt' -ex kill \
            --args "$BT_BIN" "${ARGS[@]}" --lock-order naive --deadlock-timeout 0 >"$BT_LOG" 2>&1 &
        gpid=$!
        sleep "$TIMEOUT_S" # script-level wait for the demo process, not synchronization inside the program
        # process tree: timeout ($gpid) -> gdb -> demo process
        gdbpid=$(pgrep -P "$gpid" -x gdb || true)
        child=$([[ -n $gdbpid ]] && pgrep -P "$gdbpid" || true)
        if [[ -n $child ]]; then kill -USR1 "$child" 2>/dev/null || true; fi
        wait "$gpid" 2>/dev/null || true
        if grep -q 'bank_transfer' "$BT_LOG"; then
            echo "INFO gdb backtrace saved to $BT_LOG:"
            grep -E 'bank_transfer' "$BT_LOG" | sed 's/^/INFO   /'
        else
            echo "INFO no deadlocked backtrace captured (run finished early or gdb failed) - see $BT_LOG"
        fi
    fi
fi

echo "== summary: $passes passed, $fails failed =="
[[ $fails -eq 0 ]]
