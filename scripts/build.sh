#!/bin/bash
# Configure (scripts/configure.sh, same variables) and build one board's tree, failing on any
# compiler diagnostic. This is the pass condition of the tree: every example warning-free
# under the SDK's -Weverything -pedantic-errors. CI runs it once per board.
#
#   scripts/build.sh [BUILD_DIR] [CMAKE_FLAGS...]
#   BUILD_TARGET    all_release_log (default), all_debug, all_release, all_sanitize, all, or one
#                   example's target such as 14_multicore_release_log
#   EXAMPLES_BOARD=pico BUILD_TARGET=all_debug scripts/build.sh build_pico
set -e

if [ "$1" = "-h" ] || [ "$1" = "--help" ]; then
    sed -n '2,9p' "$0" | sed 's/^# \{0,1\}//'
    exit 0
fi

BUILD_DIR="${1:-docker_build}"
shift 2>/dev/null || true
BUILD_TARGET="${BUILD_TARGET:-all_release_log}"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
"${SCRIPT_DIR}/configure.sh" "$BUILD_DIR" "$@"

# A compiler diagnostic, not the mere word: object paths such as boost_process.dir/src/error.cpp.o
# trip a bare /warning|error/ (the same regex as the justfile's build-one).
diag=': (warning|error|fatal error):|^FAILED:|^ninja: (error|build stopped)'
echo "Building ${BUILD_TARGET} in ${BUILD_DIR}..."
set +e
# as many jobs as cores: a bare --parallel is no limit at all for make (a CI runner ran out of memory)
out=$(cmake --build "${BUILD_DIR}" --target "${BUILD_TARGET}" --parallel "$(nproc)" 2>&1)
rc=$?
set -e
if [ $rc -ne 0 ]; then
    grep -nE "$diag" <<<"$out" | head -30
    echo "BUILD FAILED (${BUILD_DIR}, ${BUILD_TARGET})" >&2
    exit $rc
fi
if grep -nE "$diag" <<<"$out"; then
    echo "NOT CLEAN - warnings above (${BUILD_DIR}, ${BUILD_TARGET})" >&2
    exit 1
fi
echo "${BUILD_DIR}: ${BUILD_TARGET} built warning-free"
