#!/bin/bash
# Configure one board's build tree. The same variables and defaults as the justfile, so the
# container, CI and a shell without `just` all produce the tree `just configure` would:
#
#   KVASIR_ROOT     the SDK checkout            default ../Kvasir_SDK (a sibling of this tree)
#   CHIP_ROOT       the RP2350 chip package     default ../chip_rp2350; NOT passed for the RP2040
#                   boards, whose CMakeLists.txt computes ../chip_rp2040 itself (only `if(NOT
#                   CHIP_ROOT)`, so passing one builds a Pico against RP2350 headers)
#   EXAMPLES_BOARD  feather_rp2350 (default), pico2_w5500, pico2_w, rp2350b, pico, pico_w
#   GFX_ROOT             optional sibling, passed only when the checkout is there
#   JLINK_PROBE     optional; WIFI_SSID / WIFI_PASSPHRASE are passed through when set
#
#   scripts/configure.sh [BUILD_DIR] [CMAKE_FLAGS...]
#   EXAMPLES_BOARD=pico scripts/configure.sh build_pico
set -e

if [ "$1" = "-h" ] || [ "$1" = "--help" ]; then
    sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'
    exit 0
fi

BUILD_DIR="${1:-docker_build}"
shift 2>/dev/null || true

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "${SCRIPT_DIR}")"
PARENT="$(dirname "${ROOT}")"

EXAMPLES_BOARD="${EXAMPLES_BOARD:-feather_rp2350}"
KVASIR_ROOT="${KVASIR_ROOT:-${PARENT}/Kvasir_SDK}"
CHIP_ROOT="${CHIP_ROOT:-${PARENT}/chip_rp2350}"
GFX_ROOT="${GFX_ROOT:-${PARENT}/gfx}"

args=(-DEXAMPLES_BOARD="${EXAMPLES_BOARD}" -DKVASIR_ROOT="${KVASIR_ROOT}" -DUSE_FORCE_FETCH=ON)
case "${EXAMPLES_BOARD}" in
pico | pico_w) ;; # no CHIP_ROOT on purpose, see the header
*) args+=(-DCHIP_ROOT="${CHIP_ROOT}") ;;
esac
[ -f "${GFX_ROOT}/CMakeLists.txt" ] && args+=(-DGFX_ROOT="${GFX_ROOT}")
[ -n "${JLINK_PROBE:-}" ] && args+=(-DJLINK_PROBE="${JLINK_PROBE}")
[ -n "${WIFI_SSID:-}" ] && args+=(-DWIFI_SSID="${WIFI_SSID}" -DWIFI_PASSPHRASE="${WIFI_PASSPHRASE:-}")

# Reconfigure only when the line changed: a cached tree with the same arguments is left alone.
CONFIG_CACHE="${BUILD_DIR}/.cmake_config_cache"
CURRENT_CONFIG="CC=clang CXX=clang++ ${args[*]} $*"
if [ -f "${BUILD_DIR}/CMakeCache.txt" ] && [ -f "${CONFIG_CACHE}" ] &&
    [ "$(cat "${CONFIG_CACHE}")" = "${CURRENT_CONFIG}" ]; then
    echo "${BUILD_DIR}: already configured for ${EXAMPLES_BOARD}"
    exit 0
fi

echo "Configuring ${EXAMPLES_BOARD} in ${BUILD_DIR}..."
mkdir -p "${BUILD_DIR}"
# CC/CXX are for the native sub-builds (uc_log_printer, svd_converter); the ARM
# toolchain file is chosen by the SDK.
env CC=clang CXX=clang++ cmake -S "${ROOT}" -B "${BUILD_DIR}" "${args[@]}" "$@"
echo "${CURRENT_CONFIG}" >"${CONFIG_CACHE}"
