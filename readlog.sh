#!/usr/bin/env bash
# Flush and show the current rttlog of one example.
#
#   ./readlog.sh 05_pwm_fade            # last 60 lines of 05_pwm_fade_release_log's log
#   ./readlog.sh 05_pwm_fade 200        # last 200
#   T=14_multicore_debug ./readlog.sh
#
# uc_log_printer writes the file in ~8 KB bursts, so a freshly started run has a zero-byte log
# even though the device has been talking the whole time. SIGINT makes it close the file,
# which flushes; the printer is then restarted by the next devcycle.sh.
set -u
REPO=$(cd "$(dirname "$0")" && pwd)
BUILD_DIR=${BUILD_DIR:-$REPO/build}
shopt -s extglob
if [[ $# -ge 1 && $1 != +([0-9]) ]]; then
    T="$1_release_log"
    N=${2:-60}
else
    T=${T:?"usage: $0 <example> [lines], or T=<example>_<variant>"}
    N=${1:-60}
fi
PROBE=${PROBE:-$(sed -n 's/^JLINK_PROBE:STRING=//p' "$BUILD_DIR/CMakeCache.txt")}
printer_pattern="uc_log_printer"
[[ -n $PROBE ]] && printer_pattern="uc_log_printer .*--probe $PROBE( |\$)"
# SIGINT flushes and ends the printer; nothing restarts it until the next devcycle.sh, so the
# second readlog in a row (or one after a printer that died) shows the same file as the first.
if pkill -INT -f "$printer_pattern" 2>/dev/null; then
    sleep 2
else
    echo "warning: no printer running${PROBE:+ on probe $PROBE} - showing the file as it was; ./devcycle.sh restarts one" >&2
fi
LOG=$(ls -t "$BUILD_DIR/rtt_log/$T"/*.rttlog 2>/dev/null | head -1)
[[ -n ${LOG:-} ]] || {
    echo "no rttlog in $BUILD_DIR/rtt_log/$T"
    exit 1
}
echo "== $LOG =="
tail -n "$N" "$LOG"
