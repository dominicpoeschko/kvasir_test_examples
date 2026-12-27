#!/usr/bin/env bash
# 229's tour on the bench: the target on a Kvasir probe's debug wire, a printer on `--backend probe`.
#
#   examples/229_probe_line_numbers/host/bench.sh TREE PROBE_HOST PRINTER [AWAY]
#
#   1. a printer over TCP (--host PROBE_HOST); flash 229 (sanitize) through it; LINES|DONE; ub
#   2. that printer killed (SIGKILL), another started on the same log directory AWAY seconds later (0.5; the start
#      itself takes ~2 s more): it goes on from the place kept there
#   3. a flash again: a new boot
#   4. the printer ended (SIGTERM) and started over USB (--usb_probe any), then over TCP again
#   5. check_lines.py over every file written since step 1: every line once, in order, per boot; a line missing only
#      where the target dropped it and the printer said so
#
# No other printer may serve this target meanwhile (stop it first; the script stops none but its own, the one on
# rtt_log/229_probe_line_numbers_sanitize, and none is left running at its end).
set -uo pipefail
here=$(dirname "$(realpath "$0")")
examples=$(realpath "$here/../../..")
tree=$(realpath "$1")
probe=$2
printer=$(realpath "$3") # the printer is started from the tree
away=${4:-0.5}
target=229_probe_line_numbers_sanitize
bench="python3 -B $examples/../Kvasir_SDK/tools/kvasir_bench.py"
pp=$examples/scripts/probe_printer.sh
# the tree is configured for its J-Link: every kvasir_bench call names the Kvasir probe its printer sits on (a call
# that changes the board through a printer on another probe than the tree's is refused, 2026-12-06)
onNet="--debug-probe host:$probe"
onUsb="--debug-probe usb"
since=$(date -u +%Y-%m-%dT%H:%M:%S.000Z)
fail=0

step() { echo "== $(date -u +%H:%M:%S) $*"; }
must() {
    "$@"
    local rc=$?
    if [ $rc != 0 ]; then
        echo "!! exit $rc: $*"
        fail=1
    fi
    return $rc
}
lines_so_far() {
    cat "$tree"/rtt_log/$target/*.rttlog 2>/dev/null | grep -c '"LINES|[0-9]*"' || true
}
grow() { # wait until the log holds N more numbered lines
    local want=$(($(lines_so_far) + $1))
    for _ in $(seq 1 120); do
        [ "$(lines_so_far)" -ge $want ] && return 0
        sleep 0.5
    done
    echo "!! the log did not grow by $1 lines"
    fail=1
    return 1
}

step "1. printer over TCP, flash"
$pp stop "$tree" $target # a printer this script left on this log directory (step 4's): only that one
must $pp start "$tree" $target "$printer" --host "$probe"
must $bench flash "$tree" $target --no-build $onNet
must $bench wait-for "$tree" $target 'LINES\|DONE' --timeout 30 $onNet
must $bench ub "$tree" $target $onNet

step "2. the printer killed, another on its log directory"
must $pp kill "$tree" $target
sleep "$away" # the target logs on meanwhile; the probe reads on into the killed printer's place (since 2026-12-05:
# its 64 KiB stream ring, then the target's 16 KiB ring) and keeps it for the next one
must $pp start "$tree" $target "$printer" --host "$probe"
grow 3000

step "3. flash again: a new boot"
must $bench flash "$tree" $target --no-build $onNet
must $bench wait-for "$tree" $target 'LINES\|DONE' --timeout 30 $onNet

step "4. over USB, then TCP again"
must $pp stop "$tree" $target
must $pp start "$tree" $target "$printer" --usb_probe any
grow 3000
must $bench ub "$tree" $target $onUsb
must $pp stop "$tree" $target
must $pp start "$tree" $target "$printer" --host "$probe"
grow 3000

step "5. every line once"
must python3 -B "$here/check_lines.py" "$tree/rtt_log/$target" --since "$since" --allow-repeat-at-files --min-lines 15000
grep -h 'LINES|DONE\|LINES|AT\|LINES|FAIL\|lost' "$tree"/rtt_log/$target/*.rttlog | awk -v s="$since" -F, '$1 >= s' | cut -d, -f1,8 | tail -20
$pp stop "$tree" $target
if [ $fail = 0 ]; then echo "LINES|BENCH|PASS"; else echo "LINES|BENCH|FAIL"; fi
exit $fail
