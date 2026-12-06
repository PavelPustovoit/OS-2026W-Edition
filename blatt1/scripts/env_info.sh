#!/usr/bin/env bash
# Records hardware / OS / compiler / build information for the experiments (EXPERIMENTS.md §0.1).
#   bash scripts/env_info.sh                 -> writes results/env.txt
#   OUT=path bash scripts/env_info.sh        -> writes to another file
# Read-only: it only queries the system, it does not change anything.
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=${OUT:-results/env.txt}
mkdir -p "$(dirname "$OUT")"

section() { printf '\n## %s\n' "$1"; }
run() { printf '$ %s\n' "$*"; "$@" 2>&1 || printf '(command failed: %s)\n' "$*"; }

{
    echo "# Environment record (scripts/env_info.sh)"
    echo "date: $(date -Is)"
    echo "git commit: $(git rev-parse HEAD 2>/dev/null || echo unknown)"
    echo "git dirty files: $(git status --porcelain 2>/dev/null | wc -l)"
    echo "uptime: $(uptime)"

    section "Summary"
    if [[ $(uname -s) == Darwin ]]; then
        P=$(sysctl -n hw.logicalcpu); C=$(sysctl -n hw.physicalcpu)
        echo "cpu model: $(sysctl -n machdep.cpu.brand_string)"
    else
        P=$(nproc)
        cps=$(lscpu | awk -F: '/^Core\(s\) per socket/ {gsub(/ /,"",$2); print $2}')
        sock=$(lscpu | awk -F: '/^Socket\(s\)/ {gsub(/ /,"",$2); print $2}')
        tpc=$(lscpu | awk -F: '/^Thread\(s\) per core/ {gsub(/ /,"",$2); print $2}')
        C=$((cps * sock))
        echo "cpu model: $(lscpu | awk -F: '/^Model name/ {sub(/^ +/,"",$2); print $2}')"
        echo "sockets: $sock, cores/socket: $cps, threads/core: $tpc (SMT $([[ $tpc -gt 1 ]] && echo on || echo off))"
    fi
    echo "P (logical CPUs, nproc): $P"
    echo "C (physical cores): $C"
    echo "MemTotal: $(awk '/MemTotal/ {print $2, $3}' /proc/meminfo 2>/dev/null)"
    virt=$(systemd-detect-virt 2>/dev/null || echo none)
    wsl=no; grep -qi microsoft /proc/version 2>/dev/null && wsl=yes
    echo "virtualization (systemd-detect-virt): $virt; WSL (/proc/version contains microsoft): $wsl"
    gov=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
    echo "cpu governor: $([[ -r $gov ]] && cat $gov || echo 'not readable (no cpufreq in guest)')"
    for ps in /sys/class/power_supply/*; do
        [[ -r $ps/online ]] && echo "power supply $(basename "$ps") online: $(cat "$ps/online")"
        [[ -r $ps/status ]] && echo "power supply $(basename "$ps") status: $(cat "$ps/status")"
    done
    echo "release CFLAGS (Makefile): $(make -s -p -n 2>/dev/null | awk -F':= ' '/^CFLAGS_release/ {print $2; exit}')"
    echo "release CFLAGS expanded: $(grep -E '^BASE_CFLAGS' Makefile | sed 's/^BASE_CFLAGS *:= *//') -O2"
    kcfg=$( (zcat /proc/config.gz 2>/dev/null || cat /boot/config-"$(uname -r)" 2>/dev/null) | grep -E '^CONFIG_HZ=|^CONFIG_TICK_CPU_ACCOUNTING' | tr '\n' ' ')
    echo "kernel HZ / tick accounting: ${kcfg:-unknown} (tick-based CPU accounting => CLOCK_PROCESS_CPUTIME_ID coarse for short regions)"

    section "uname"; run uname -a
    section "os-release"; cat /etc/os-release 2>/dev/null
    section "/proc/version"; cat /proc/version 2>/dev/null
    section "gcc"; run gcc --version
    section "python"; run python3 --version
    python3 -c 'import matplotlib; print("matplotlib", matplotlib.__version__)' 2>&1
    section "lscpu"; run lscpu
    section "caches (lscpu -C)"; run lscpu -C
    section "meminfo (head)"; head -5 /proc/meminfo
} >"$OUT"
echo "wrote $OUT" >&2
