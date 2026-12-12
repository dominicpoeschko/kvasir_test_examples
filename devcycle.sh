#!/usr/bin/env bash
# kill printer -> flash (verified) -> restart printer headless, for one example.
#
#   ./devcycle.sh 05_pwm_fade              # flashes 05_pwm_fade_release_log
#   ./devcycle.sh 05_pwm_fade debug        # any of debug / release / release_log / sanitize
#   T=14_multicore_release_log ./devcycle.sh
#   DRY_RUN=1 ./devcycle.sh 05_pwm_fade      # print target, device, probe, printer; touch nothing
#
# Copied from i2c_testing/devcycle.sh, which came from defender_display's; the changes are
# that the target is "<example>_<variant>", that the J-Link device name comes from the tree
# (the chip package's kvasir_chip(MPU): RP2350_M33_0 or RP2040_M0_0, so build_pico works too), and
# that the printer is built if the tree does not have it yet. The probe comes from the tree's
# JLINK_PROBE cache entry (cmake -DJLINK_PROBE="Base Black" ...) or $PROBE.
#
# The J-Link EDU probe pops a terms-of-use dialog once per calendar day that blocks every
# connect until someone clicks it; the helper below pre-accepts it.
set -u
REPO=$(cd "$(dirname "$0")" && pwd)
BUILD_DIR=${BUILD_DIR:-$REPO/build}
cd "$BUILD_DIR"

if [[ $# -ge 1 ]]; then
    T="$1_${2:-release_log}"
else
    T=${T:?"usage: $0 <example> [variant], or T=<example>_<variant>"}
fi

PROBE=${PROBE:-$(sed -n 's/^JLINK_PROBE:STRING=//p' CMakeCache.txt)}

# The J-Link device name: the chip package's kvasir_chip(MPU ...), which the log_<target> targets
# pass to the printer as --device - read back from this tree's build.ninja, so a new chip package
# needs no edit here. EXAMPLES_BOARD is the fallback for a tree without a log target.
if [[ -z ${DEVICE:-} ]]; then
    DEVICE=$(grep -o -m1 -- '--device [A-Za-z0-9_]*' build.ninja 2>/dev/null | sed 's/^--device //')
fi
if [[ -z $DEVICE ]]; then
    case $(sed -n 's/^EXAMPLES_BOARD:STRING=//p' CMakeCache.txt) in
    pico | pico_w) DEVICE=RP2040_M0_0 ;;
    *) DEVICE=RP2350_M33_0 ;;
    esac
fi

# The printer is a host tool built in a nested tree; the SDK attaches it only to the log_<target>
# targets, so a tree that has only ever built firmware does not have it. `-x` is the test: the
# host-build shim is a custom target that always "succeeds", so the build's exit code is not.
PRINTER=kvasir_uc_log/uc_log_printer_host_build/uc_log_printer
if [[ -n ${DRY_RUN:-} ]]; then
    echo "tree     $BUILD_DIR"
    echo "target   flash_$T"
    echo "device   $DEVICE"
    echo "probe    ${PROBE:-(the only one connected)}"
    echo "printer  $PRINTER$([[ -x $PRINTER ]] || echo ' (missing: would build it)')"
    exit 0
fi
if [[ ! -x $PRINTER ]]; then
    echo "building uc_log_printer (first log in this tree)"
    if ! cmake --build . --target uc_log_printer >/dev/null 2>&1 || [[ ! -x $PRINTER ]]; then
        echo "PRINTER MISSING: $BUILD_DIR/$PRINTER did not build (cmake --build $BUILD_DIR --target uc_log_printer)" >&2
        exit 1
    fi
fi

printer_pattern="uc_log_printer"
probe_args=()
if [[ -n $PROBE ]]; then
    printer_pattern="uc_log_printer .*--probe $PROBE( |\$)"
    probe_args=(--probe "$PROBE")
fi

# Borrowed rather than copied: a second copy is how the original drifted.
# Located relative to this checkout, so moving the tree does not silently
# disable it -- an absolute path here once did, and it looks like dead hardware.
ACCEPT=${JLINK_ACCEPT:-$REPO/../wiznet_playground/scripts/jlink_accept_terms.sh}
[[ -x $ACCEPT ]] && "$ACCEPT" || true

while pgrep -f "$printer_pattern" >/dev/null; do
    pkill -INT -f "$printer_pattern"
    sleep 0.5
done

# Verify properly: JLinkExe prints "Script processing completed." even when it never reached
# the target, so that string alone is NOT proof of a flash.
out=$(cmake --build . --target "flash_$T" 2>&1)
rc=$?
if [[ $rc -ne 0 ]] || grep -qiE "Could not connect|Cannot connect|Failed to (connect|halt)" <<<"$out"; then
    echo "FLASH FAILED (target not programmed)"
    grep -iE "could not connect|cannot connect|error|terms of use" <<<"$out" | head -5
    exit 1
fi
echo "FLASH OK ($T)"

mkdir -p "rtt_log/$T"
# the tree's SWD speed (its SWD_SPEED, else uc_log's default), from the flash and log targets in build.ninja
SPEED=${JLINK_SPEED:-$(grep -oE -- '-[Ss]peed [0-9]+' build.ninja | head -1 | awk '{print $2}')}
[[ -n $SPEED ]] || {
    echo "no SWD speed in $PWD/build.ninja"
    exit 1
}
nohup "$PRINTER" \
    --device "$DEVICE" --speed "$SPEED" \
    --map_file "$T.map" --hex_file "${T}_flash.hex" \
    --string_constants_file "${T}_string_constants.json" \
    --build_command "cmake --build . --target=$T" \
    --log_dir "$PWD/rtt_log/$T" \
    "${probe_args[@]}" \
    --disable_ui >"rtt_log/$T/printer.out" 2>&1 &
printer_pid=$!
# A printer that cannot open the probe (another one holds it, wrong device name, no probe) exits
# at once; "PRINTER STARTED" used to be printed regardless, over a log file that never grew.
sleep 1
if ! kill -0 "$printer_pid" 2>/dev/null; then
    echo "PRINTER DIED ($T, device $DEVICE${PROBE:+, probe $PROBE}); its output:" >&2
    tail -n 20 "rtt_log/$T/printer.out" >&2
    exit 1
fi
echo "PRINTER STARTED ($T, device $DEVICE${PROBE:+, probe $PROBE})"
