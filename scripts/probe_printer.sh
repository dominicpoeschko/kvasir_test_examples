#!/usr/bin/env bash
# A printer for one example through a Kvasir probe (kvasir_probe) instead of a J-Link: the target's own
# `<target>.printer_args` without `--probe X`, plus `--backend probe`, the way to the probe and the log directory
# kvasir_bench.py looks in (`rtt_log/<target>`, control.sock there). Headless and detached; its console goes to
# `rtt_log/<target>/printer.out`.
#
#   scripts/probe_printer.sh start TREE TARGET PRINTER [ARGS...]   # ARGS: --host <probe> or --usb_probe any, ...
#   scripts/probe_printer.sh stop TREE TARGET                      # SIGTERM to the printer of that log directory
#   scripts/probe_printer.sh kill TREE TARGET                      # SIGKILL: no clean end, the place file as it is
#
# PRINTER: the uc_log_printer binary that speaks the probe's wire (kvasir_probe/build/clang/uc_log_build/
# uc_log_printer). Only the printer whose --log_dir is this target's is stopped: never another one.
set -euo pipefail
cmd=$1
tree=$(realpath "$2")
target=$3
shift 3
log_dir=$tree/rtt_log/$target

pid_of() {
    # the pattern is built here, the plain text of it is in no command line of this shell
    local pattern='[u]c_log_printer.*--log_dir '"$log_dir"'( |$)'
    pgrep -f -- "$pattern" || true
}

case $cmd in
stop | kill)
    pid=$(pid_of)
    [ -z "$pid" ] && exit 0
    if [ "$cmd" = kill ]; then kill -KILL $pid; else kill $pid; fi
    for _ in $(seq 1 50); do
        kill -0 $pid 2>/dev/null || exit 0
        sleep 0.2
    done
    echo "printer $pid did not end" >&2
    exit 1
    ;;
start)
    printer=$1
    shift
    if [ -n "$(pid_of)" ]; then
        echo "a printer for $target runs already: $(pid_of)" >&2
        exit 1
    fi
    mapfile -t args <"$tree/$target.printer_args"
    own=()
    skip=0
    for a in "${args[@]}"; do
        if [ $skip = 1 ]; then
            skip=0
            continue
        fi
        if [ "$a" = --probe ]; then
            skip=1
            continue
        fi
        own+=("$a")
    done
    mkdir -p "$log_dir"
    cd "$tree"
    setsid nohup "$printer" "${own[@]}" --backend probe "$@" --build_command true --log_dir "$log_dir" \
        --disable_ui >"$log_dir/printer.out" 2>&1 </dev/null &
    sleep 3
    if [ -z "$(pid_of)" ]; then
        echo "the printer ended at once:" >&2
        tail -20 "$log_dir/printer.out" >&2
        exit 1
    fi
    ;;
*)
    echo "start|stop|kill" >&2
    exit 2
    ;;
esac
