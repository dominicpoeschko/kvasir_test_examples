#!/usr/bin/env bash
# Show the current log of one example: from its running printer's history, else the end of the last log file.
#
#   ./readlog.sh 05_pwm_fade            # last 60 lines of 05_pwm_fade_release_log's log
#   ./readlog.sh 05_pwm_fade 200        # last 200
#   T=14_multicore_debug ./readlog.sh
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
# shellcheck source=kvasir-probe.sh
source "$REPO/kvasir-probe.sh"
probe_readlog "$T" "$N" && exit 0
echo "warning: no printer serves $T - showing the file as it was; ./devcycle.sh starts one" >&2
LOG=$(ls -t "$BUILD_DIR/rtt_log/$T"/*.rttlog 2>/dev/null | head -1)
[[ -n ${LOG:-} ]] || {
    echo "no rttlog in $BUILD_DIR/rtt_log/$T"
    exit 1
}
echo "== $LOG =="
tail -n "$N" "$LOG"
