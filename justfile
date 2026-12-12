# Build, flash and log helpers for the Kvasir examples.
#
#   just                     # this list, with examples
#   just build               # every example, release_log, on the default board
#   just build 14_multicore  # one example, all four variants
#   just cycle 14_multicore  # flash it and restart the log printer
#   just readlog 14_multicore 80
#   just build-all           # all four variants, on every board
#   just matrix=quick build-all   # all four on feather + pico, sanitize on the others
#   just configure-all       # every board's tree configured, nothing built
#   just boards              # the six boards and their build trees
#
# SIX BOARDS, six build trees. Each is a separate CMake configuration, and the
# board is chosen per recipe:
#
#   feather   Adafruit Feather RP2350 with HSTX   build/          (the default)
#   pico2     Pico 2 + W5500                      build_pico2/
#   pico2w    Pico 2 W (radio)                    build_pico2w/
#   rp2350b   a bare RP2350B, 48 GPIOs            build_rp2350b/
#   pico      Pico + W5500        (RP2040)        build_pico/
#   picow     Pico W (radio)      (RP2040)        build_picow/
#
# rp2350b is not a product board: it is the only tree whose chip has GPIO 30..47,
# and 76_ws2812_gpio37 (the PIO GPIO-window regression) exists nowhere else.
#
# `just build-all` with no board builds ALL SIX - both chip families, both pin
# counts and both radio boards - because a regression that shows on only one of
# them is exactly what a single-board build misses. Naming a board narrows it to
# that one tree:
#
#   just board=pico2w build-all
#
# The RP2040 boards deliberately get NO -DCHIP_ROOT: CMakeLists.txt:72-79 (the
# EXAMPLES_CHIP_RP2040 block) computes chip_rp2040 itself, but only `if(NOT
# CHIP_ROOT)`, so passing one would build
# them against the RP2350 package. The RP2350 boards must have it: the SDK has
# no default for it. That asymmetry is the reason `chip_flag` exists below.
#
# The two radio boards take WIFI_SSID and WIFI_PASSPHRASE from the environment,
# never from this file - credentials are not build flags. They are not needed to
# COMPILE: CMakeLists.txt defaults both to "", which the examples read as "do not
# join", so the radio boards build like any other. They are needed to RUN, so
# `flash` and `cycle` refuse on a tree configured without them:
#
#   WIFI_SSID=... WIFI_PASSPHRASE=... just board=pico2w reconfigure
#
# `just` itself: `sudo pacman -S just` (or `cargo install just`).

set shell := ["bash", "-euo", "pipefail", "-c"]
# Assignments are evaluated when a recipe uses them: the compiler/library mapping (fw.py config) starts python only
# for a recipe that needs a tree, never for a root recipe that merely loads this module.
set lazy := true

root := source_directory()
self := source_file()   # not justfile(): that names the ROOT justfile when loaded as a module
tree := parent_directory(root)
# No -j on the cmake --build lines: ninja picks its own parallelism (cpus + 2)
# and, under the work tree's `just build`, draws from GNU make's shared job
# pool instead - an explicit -j would opt it out of that pool.

# Kvasir_SDK: $KVASIR_ROOT, else the sibling checkout, else a shallow clone of master (no submodules) in .kvasir_sdk/ -
# only for its tools (fw.py, tidy.py, kvasir_bench.py), which recipes need before CMake runs; CMake fetches its own copy
# into the tree's _deps. `just clean-all` removes the clone, the next recipe clones master again.
sibling_sdk := tree / "Kvasir_SDK"
kvasir_root := env('KVASIR_ROOT', if path_exists(sibling_sdk / "tools" / "fw.py") == "true" { sibling_sdk } else { root / ".kvasir_sdk" })
# The shared guard and build-all filter (Kvasir_SDK/tools/fw.py), from the SDK this tree builds with
fw := shell('[ -f "$1/tools/fw.py" ] || [ "$1" != "$2" ] || git clone --quiet --depth 1 https://github.com/kvasir-io/Kvasir_SDK.git "$1" >&2; echo "$1/tools/fw.py"', kvasir_root, root / ".kvasir_sdk")
chip_root := env('CHIP_ROOT', tree / 'chip_rp2350')
chip_root_rp2040 := env('CHIP_ROOT_RP2040', tree / 'chip_rp2040')
# Both roots or none: the SDK checkout and the board's chip package go to CMake together; without them (a lone clone:
# the tools clone in .kvasir_sdk/ has no submodules and never goes to CMake) CMakeLists.txt fetches both and kvasir_devices.
siblings := if kvasir_root != root / ".kvasir_sdk" { path_exists(if is_rp2040 == "yes" { chip_root_rp2040 } else { chip_root }) } else { "false" }
gfx_root := env('GFX_ROOT', tree / 'gfx')

probe := env('JLINK_PROBE', if sel == "pico" { "EDU" } else { "Base Black" })

# SWD clock in kHz for the board's J-Link, empty = the probe's maximum. The Pico's connects and resets are not
# reliable at 4 MHz and above, so it runs at 2 MHz; the others run at the maximum.
swd_speed := env('SWD_SPEED', if sel == "pico" { "2000" } else { "" })

# Empty means "the default set": build-all then covers both chip families,
# while every single-board recipe (cycle, flash, readlog, targets, clean) falls
# back to `sel` below. Naming a board pins all of them to that one tree.
board := ""
boards_list := "feather pico2 pico2w rp2350b pico picow"

# The board every single-board recipe acts on
sel := if board == "" { "feather" } else { board }

# What build-all covers when no board is named: everything, both chip families
# and both radio boards. Credentials are a run-time matter, not a build-time one
# - see the note on WIFI_SSID at the top.
default_boards := boards_list
build_boards := if board == "" { default_boards } else { board }

variants := "debug release release_log sanitize"
default_variant := "release_log"

# What build-one (and so build-all) builds on a board. `full`: every variant on every board - the rule for calling an
# example done. `quick` (the root `just build`): every variant on one board per chip family, `sanitize` on the others;
# board-specific code still compiles on every board, what is left out is the same source under other optimisation/log
# settings on a second board of the same chip.
matrix := "full"
quick_all_variant_boards := "feather pico"
quick_variants := "sanitize"

# The build directory for the selected board
# The ARM compiler: clang (the default) or gcc. `just compiler=gcc build-all` here, or KVASIR_COMPILER=gcc in the
# environment (the work tree's `just compiler=gcc build` sets it for every module). A gcc build has trees of its
# own - the clang tree's name with _gcc - so both stay configured side by side.
compiler := env('KVASIR_COMPILER', 'clang')
# The C and C++ libraries: llvm (libc++ + llvm-libc, clang's default) or newlib (libstdc++ + newlib, gcc's default).
# `just libs=newlib build-all` here, or KVASIR_LIBS in the environment (the work tree's `just libs=newlib build`).
# The compiler's own default keeps the tree name above; the other one adds _newlib (clang) or _llvm (gcc): build,
# build_newlib, build_gcc, build_gcc_llvm.
libs := env('KVASIR_LIBS', if compiler == "gcc" { "newlib" } else { "llvm" })
compiler_suffix := shell('python3 -B "$1" config --compiler "$2" --libs "$3" suffix', fw, compiler, libs)
compiler_flag := shell('python3 -B "$1" config --compiler "$2" --libs "$3" cmake-flags', fw, compiler, libs)
build_dir := root / (if sel == "feather" { "build" } \
                     else if sel == "pico2" { "build_pico2" } \
                     else if sel == "pico2w" { "build_pico2w" } \
                     else if sel == "rp2350b" { "build_rp2350b" } \
                     else if sel == "pico" { "build_pico" } \
                     else if sel == "picow" { "build_picow" } \
                     else { "build_UNKNOWN_BOARD" }) + compiler_suffix

# -DEXAMPLES_BOARD= for the selected board
board_flag := if sel == "feather" { "feather_rp2350" } \
              else if sel == "pico2" { "pico2_w5500" } \
              else if sel == "pico2w" { "pico2_w" } \
              else if sel == "rp2350b" { "rp2350b" } \
              else if sel == "pico" { "pico" } \
              else if sel == "picow" { "pico_w" } \
              else { "" }

# RP2040 boards derive their own chip root - see the note at the top
is_rp2040 := if sel == "pico" { "yes" } else if sel == "picow" { "yes" } else { "no" }
needs_wifi := if sel == "pico2w" { "yes" } else if sel == "picow" { "yes" } else { "no" }

# This list, with examples. `just` on its own.
default:
    @just --list --unsorted
    @echo ""
    @echo "EXAMPLES"
    @echo "  just build 14_multicore          one example, all four variants"
    @echo "  just build-all                   every example, four variants, every board"
    @echo "  just build-variant release       every example, one variant"
    @echo "  just cycle 14_multicore          flash it, restart the printer"
    @echo "  just readlog 14_multicore 80     its last 80 log lines"
    @echo "  just board=pico2w build-all      one named board only"
    @echo "  just configure-all               configure every board's tree, build nothing"
    @echo "  just examples                    every example name"
    @echo "  just sizes                       flash and RAM per built release executable"
    @echo "  just test                        the host test of common/ (build_host)"
    @echo "  just format-check                what clang-format would rewrite"
    @echo "  just warnings-audit              which SDK -Wno- flags the examples need (slow)"
    @echo ""
    @echo "BOARDS    {{ boards_list }}   (currently: {{ sel }} -> {{ build_dir }})"
    @echo "VARIANTS  {{ variants }}"
    @echo "BUILD-ALL {{ build_boards }}"

# The six boards, their CMake board names and their build trees
boards:
    #!/usr/bin/env bash
    printf '  %-9s %-16s %s\n' board EXAMPLES_BOARD tree
    printf '  %-9s %-16s %s\n' feather feather_rp2350 build
    printf '  %-9s %-16s %s\n' pico2 pico2_w5500 build_pico2
    printf '  %-9s %-16s %s  (needs WIFI_SSID/WIFI_PASSPHRASE)\n' pico2w pico2_w build_pico2w
    printf '  %-9s %-16s %s  (RP2350B, 48 GPIOs)\n' rp2350b rp2350b build_rp2350b
    printf '  %-9s %-16s %s  (RP2040)\n' pico pico build_pico
    printf '  %-9s %-16s %s  (RP2040, needs WIFI_SSID/WIFI_PASSPHRASE)\n' picow pico_w build_picow

# Every example name, from the add_example() calls
examples:
    @sed -n 's/^add_example(\([A-Za-z0-9_]*\).*/  \1/p' "{{ root }}/CMakeLists.txt"

# Wipe a build tree the checkout outgrew: a moved source directory, a recorded dependency checkout (any *_ROOT in
# the cache) that no longer exists, a tree configured with another generator (every recipe here drives Ninja), or a
# configure that never finished (an interrupted one leaves a CMakeCache.txt without CMAKE_PROJECT_NAME). Without
# this CMake refuses outright: "the current CMakeCache.txt directory ... is different than the directory".
# Kvasir_SDK/tools/fw.py guard.
[private]
guard:
    @python3 -B "{{ fw }}" guard --tree "{{ build_dir }}" --source "{{ root }}"

# Configure the selected board's tree if it is not configured yet
configure: guard
    #!/usr/bin/env bash
    set -euo pipefail
    if [ -z "{{ board_flag }}" ]; then
        echo "unknown board '{{ sel }}'; known: {{ boards_list }}" >&2
        exit 1
    fi
    # build.ninja, not CMakeCache.txt: an interrupted configure leaves a cache and no build files.
    if [ -f "{{ build_dir }}/build.ninja" ]; then exit 0; fi

    args=()
    GFX_ROOT_PATH="{{ gfx_root }}"
    if [ "{{ siblings }}" != true ]; then
        echo "==> no sibling checkouts; FetchContent will clone into {{ build_dir }}/_deps"
    elif [ "{{ is_rp2040 }}" = yes ]; then
        # No -DCHIP_ROOT on purpose: CMakeLists.txt only finds the RP2040
        # package `if(NOT CHIP_ROOT)`, so passing one silently builds an
        # RP2040 board against the RP2350 headers.
        args+=(-DKVASIR_ROOT="{{ kvasir_root }}")
        just --justfile "{{ self }}" chip-check
    else
        args+=(-DKVASIR_ROOT="{{ kvasir_root }}" -DCHIP_ROOT="{{ chip_root }}")
    fi

    # Credentials are NOT needed to compile: CMakeLists.txt:102-107 defaults both to
    # "", which the examples read as "do not join". Refusing here is what used to
    # keep the radio boards out of every build. They are needed to run, so the
    # tree records what it was configured with and wifi-check (below) stops a
    # flash onto a tree that cannot join anything.
    if [ "{{ needs_wifi }}" = yes ]; then
        if [ -n "${WIFI_SSID:-}" ]; then
            args+=(-DWIFI_SSID="$WIFI_SSID" -DWIFI_PASSPHRASE="${WIFI_PASSPHRASE:-}")
        else
            echo "note: {{ sel }} configured without WIFI_SSID - it will build," >&2
            echo "      but the firmware joins no network. To flash it:" >&2
            echo "      WIFI_SSID=... WIFI_PASSPHRASE=... just board={{ sel }} reconfigure" >&2
        fi
    fi

    # gfx is optional: CMakeLists.txt leaves out the examples that need it
    # when it is missing. Naming a path that is not there would still put it in the
    # cache, where `guard` above reads it as "the checkout moved" and wipes the
    # tree on every call, so an absent sibling is passed as nothing at all.
    if [ -f "$GFX_ROOT_PATH/CMakeLists.txt" ]; then
        args+=(-DGFX_ROOT="$GFX_ROOT_PATH")
    else
        echo "note: no gfx checkout at $GFX_ROOT_PATH - the examples that draw are skipped" >&2
    fi

    # CC/CXX are for the NATIVE sub-builds (uc_log_printer, svd_converter,
    # the mcufont encoder); the ARM toolchain file is chosen by the SDK
    # from COMPILE_TARGET.
    env CC=clang CXX=clang++ cmake -S "{{ root }}" -B "{{ build_dir }}" -G Ninja \
        {{ compiler_flag }} \
        -DEXAMPLES_BOARD={{ board_flag }} \
        -DUSE_FORCE_FETCH=ON \
        {{ if probe == "" { "" } else { "-DJLINK_PROBE='" + probe + "'" } }} \
        -DSWD_SPEED={{ swd_speed }} \
        "${args[@]}"

# A dangling link fails as a missing header, several minutes into a build. The
# links into kvasir_work's top-level checkouts are the root's `just link` / `just repair`.
# Check chip_rp2040's rp_common and cortex_common before configuring against it
chip-check:
    #!/usr/bin/env bash
    set -euo pipefail
    for p in src/chip/rp_common core/src/cortex_common; do
        [ -d "{{ chip_root_rp2040 }}/$p" ] || { echo "{{ chip_root_rp2040 }}/$p is missing or dangling:" \
            "run 'just repair' in the kvasir_work root" >&2; exit 1; }
    done

# Refuse to flash a radio board whose tree was configured without credentials.
# The cache is the record: configure is a no-op once the tree exists, so setting
# WIFI_SSID afterwards changes nothing until `reconfigure`.
[private]
wifi-check:
    #!/usr/bin/env bash
    set -euo pipefail
    [ "{{ needs_wifi }}" = yes ] || exit 0
    cache="{{ build_dir }}/CMakeCache.txt"
    [ -f "$cache" ] || exit 0
    if [ -z "$(sed -n 's/^WIFI_SSID:STRING=//p' "$cache")" ]; then
        echo "{{ sel }} was configured without WIFI_SSID: it would join no network." >&2
        echo "  WIFI_SSID=... WIFI_PASSPHRASE=... just board={{ sel }} reconfigure" >&2
        exit 1
    fi

# Wipe the selected board's tree and configure it again
reconfigure: clean configure

# Build one example, all four variants. e.g. `just build 14_multicore`
build example: configure
    cmake --build "{{ build_dir }}" --target {{ example }}

# Build every example in one variant. e.g. `just build-variant release`
build-variant variant=default_variant: configure
    cmake --build "{{ build_dir }}" --target all_{{ variant }}

# One board, every example, all four variants. Silence is the pass condition.
# build-all drives this once per board.
[private]
build-one: configure
    #!/usr/bin/env bash
    set -uo pipefail
    case "{{ matrix }}" in
        full) vs="{{ variants }}" ;;
        quick) if [[ " {{ quick_all_variant_boards }} " == *" {{ sel }} "* ]]; then vs="{{ variants }}"; else vs="{{ quick_variants }}"; fi ;;
        *) echo "matrix must be full or quick, got '{{ matrix }}'" >&2; exit 2 ;;
    esac
    targets=()
    for v in $vs; do targets+=("all_$v"); done
    exec python3 -B "{{ fw }}" build-all --tree "{{ build_dir }}" --ok "{{ sel }}: every example built warning-free in: $vs" -- "${targets[@]}"

# Every example, all four variants, on every board. board=X narrows it to one.
build-all:
    #!/usr/bin/env bash
    # All six trees: both chip families, both pin counts and both radio boards. A regression that
    # shows on only one of them is exactly what a single-board build misses.
    set -uo pipefail
    failed=()
    for b in {{ build_boards }}; do
        echo "==> board $b"
        just --justfile "{{ self }}" board="$b" matrix="{{ matrix }}" build-one || failed+=("$b")
    done
    if [ ${#failed[@]} -ne 0 ]; then
        echo "FAILED: ${failed[*]}" >&2
        exit 1
    fi
    echo "{{ build_boards }}: every example built warning-free (matrix {{ matrix }})"

# Serial: configure touches chip_rp2040's symlinks and the SDK's submodules.
# Configure every board's tree without building. board=X narrows it to one.
configure-all:
    #!/usr/bin/env bash
    set -uo pipefail
    failed=()
    for b in {{ build_boards }}; do
        echo "==> board $b"
        just --justfile "{{ self }}" board="$b" configure || failed+=("$b")
    done
    [ ${#failed[@]} -eq 0 ] && echo "{{ build_boards }}: configured" \
        || { echo "FAILED: ${failed[*]}" >&2; exit 1; }

# ---------------------------------------------------------------------------
# The board
# ---------------------------------------------------------------------------

# Flash one example and restart the log printer on it. The inner loop.
cycle example variant=default_variant:
    #!/usr/bin/env bash
    set -euo pipefail
    just --justfile "{{ self }}" configure
    just --justfile "{{ self }}" wifi-check
    PROBE="{{ probe }}" BUILD_DIR="{{ build_dir }}" \
        "{{ root }}/devcycle.sh" {{ example }} {{ variant }}

# Flush the printer and show one example's last N log lines
readlog example lines="60":
    BUILD_DIR="{{ build_dir }}" "{{ root }}/readlog.sh" {{ example }} {{ lines }}

# Build one example variant and write it to the board, printer untouched
flash example variant=default_variant: configure wifi-check
    cmake --build "{{ build_dir }}" --target flash_{{ example }}_{{ variant }}

# Reset the board through the probe
reset: configure
    cmake --build "{{ build_dir }}" --target reset

# ---------------------------------------------------------------------------

# Every target CMake generates, for when a name is not obvious
targets: configure
    @cmake --build "{{ build_dir }}" --target help | sed 's/^\.\.\. //' | sort

# Flash and RAM of every built release executable, largest flash first
sizes:
    #!/usr/bin/env bash
    set -euo pipefail
    # The same llvm-size the SDK's toolchain file found (arm_clang.cmake caches it as
    # llvm-size:FILEPATH); the one on PATH if the tree is not configured.
    size=$(sed -n 's/^llvm-size:FILEPATH=//p' "{{ build_dir }}/CMakeCache.txt" 2>/dev/null || true)
    size=${size:-llvm-size}
    shopt -s nullglob
    elfs=("{{ build_dir }}"/*_release.elf)
    if [ ${#elfs[@]} -eq 0 ]; then
        echo "no *_release.elf in {{ build_dir }}: just build-variant release" >&2
        exit 1
    fi
    # Berkeley format: text data bss. Flash is text + data (the code and the initialised
    # data's image); bss is what the linker reserves in RAM, which in the SDK's linker
    # files includes the stack region, so it reads as "all of RAM" for every example.
    printf '%9s %9s %9s %9s  %s\n' flash text data bss example
    "$size" -B "${elfs[@]}" | awk 'NR > 1 { n = $6; sub(/.*\//, "", n); sub(/_release\.elf$/, "", n);
        printf "%9d %9d %9d %9d  %s\n", $1 + $2, $1, $2, $3, n }' | sort -rn

# The host test of common/ (tests/CMakeLists.txt: Units.hpp on the host compiler)
test:
    #!/usr/bin/env bash
    set -euo pipefail
    if [ ! -d "{{ root }}/build_host" ]; then
        echo "no host test tree yet. Create it with:" >&2
        echo "  cmake -S {{ root }}/tests -B {{ root }}/build_host -G Ninja && cmake --build {{ root }}/build_host" >&2
        exit 1
    fi
    ctest --test-dir "{{ root }}/build_host" --output-on-failure

# The sources clang-format governs: the examples, what they share, and the host test.
# The style is the checked-in .clang-format (the machine default on 2026-09-14).
[private]
sources:
    #!/usr/bin/env bash
    set -euo pipefail
    dirs=()
    for d in common examples tests; do [ -d "{{ root }}/$d" ] && dirs+=("{{ root }}/$d"); done
    find "${dirs[@]}" \( -name '*.hpp' -o -name '*.cpp' \) -print | sort

# List the sources clang-format would rewrite
format-check:
    #!/usr/bin/env bash
    set -euo pipefail
    mapfile -t files < <(just --justfile "{{ self }}" sources)
    [ ${#files[@]} -ne 0 ] || { echo "no sources found"; exit 0; }
    dirty=()
    for f in "${files[@]}"; do
        clang-format --dry-run --Werror "$f" >/dev/null 2>&1 || dirty+=("$f")
    done
    if [ ${#dirty[@]} -eq 0 ]; then
        echo "${#files[@]} files, all formatted"
        exit 0
    fi
    printf 'would reformat (%d of %d):\n' "${#dirty[@]}" "${#files[@]}"
    printf '  %s\n' "${dirty[@]#{{ root }}/}"
    exit 1

# Rewrite those sources in place. Nothing else calls this - the diff is yours.
format:
    #!/usr/bin/env bash
    set -euo pipefail
    mapfile -t files < <(just --justfile "{{ self }}" sources)
    [ ${#files[@]} -ne 0 ] || { echo "no sources found"; exit 0; }
    clang-format -i "${files[@]}"
    echo "formatted ${#files[@]} files"

# SLOW: one full all_release_log rebuild of the selected tree per suppression (about
# twenty of them), because a compile flag change rebuilds everything. The tree's flags
# are restored afterwards.
# Which of the SDK's -Wno- suppressions the examples no longer need (slow, see above)
warnings-audit: configure
    #!/usr/bin/env bash
    set -uo pipefail
    # The suppressions, from the SDK's own list (kvasir_clang_warning_flags in kvasir_warnings.cmake).
    # -Wno-unknown-warning-option is there so that a flag clang does not know is not an
    # error; turning it back on would only test clang, so it is skipped.
    flags=$(sed -n '/^set(kvasir_clang_warning_flags/,/)/p' "{{ kvasir_root }}/cmake/kvasir_warnings.cmake" \
        | grep -oE -- '-Wno-[a-z0-9+-]+' | sort -u | grep -v unknown-warning-option)
    # Re-enabling by prepending -W<name> to CMAKE_CXX_FLAGS would not work: the SDK's
    # -Wno- comes later on the compile line and the last one wins. EXAMPLES_EXTRA_WARNINGS
    # is appended by CMakeLists.txt to every example target after the SDK's flags.
    clean=()
    dirty=()
    for f in $flags; do
        w="-W${f#-Wno-}"
        echo "==> $w"
        cmake -S "{{ root }}" -B "{{ build_dir }}" -DEXAMPLES_EXTRA_WARNINGS="$w" >/dev/null || { echo "configure failed" >&2; break; }
        out=$(cmake --build "{{ build_dir }}" --target all_release_log 2>&1)
        n=$(grep -cE ': warning: ' <<<"$out" || true)
        if [ "$n" -eq 0 ]; then
            clean+=("$w")
            echo "    clean: the suppression is not needed by the examples"
        else
            dirty+=("$w ($n)")
            echo "    $n diagnostics"
        fi
    done
    cmake -S "{{ root }}" -B "{{ build_dir }}" -DEXAMPLES_EXTRA_WARNINGS="" >/dev/null
    echo
    echo "suppressions the examples do not need (${#clean[@]}):"
    printf '  %s\n' "${clean[@]}"
    echo "still needed, with the diagnostic count (${#dirty[@]}):"
    printf '  %s\n' "${dirty[@]}"

# Remove the selected board's build tree
clean:
    rm -rf "{{ build_dir }}"

# Remove every board's build tree and the cloned SDK tools (.kvasir_sdk/)
clean-all:
    #!/usr/bin/env bash
    set -euo pipefail
    # A glob, not a hand-kept board list: build_rp2350b was added to build_dir
    # and never added here, so it outlived every clean-all.
    shopt -s nullglob
    rm -rf "{{ root }}/build" "{{ root }}/docker_build" "{{ root }}"/build_* "{{ root }}/.kvasir_sdk"
    echo "build trees and the cloned SDK tools removed"

# --- clang-tidy ----------------------------------------------------------------

# Kvasir_SDK/tools/tidy.py with the SDK's .clang-tidy; a source is tidied once per core, from the first tree that has
# it. Findings in this repository fail, the libraries' count as foreign. `just tidy --changed`, `just tidy --fix`,
# `--audit <check>`, `--only '<glob>'`. Configure a board first (`just board=<b> configure`) to include it.
# clang-tidy over every configured clang board tree (exit 0 clean, 1 findings)
[positional-arguments]
tidy *args:
    #!/usr/bin/env bash
    set -euo pipefail
    trees=()
    while read -r t; do trees+=(--tree "$t"); done < <(just --justfile "{{ source_file() }}" tidy-trees)
    [ ${#trees[@]} -gt 0 ] || { echo "no configured clang tree: just configure first" >&2; exit 2; }
    exec python3 -B "{{ kvasir_root }}/tools/tidy.py" "${trees[@]}" --repo "{{ root }}" \
        {{ if path_exists(tree / "tools" / "tidy_keep_workspace.toml") == "true" { "--overlay '" + tree / "tools" / "tidy_keep_workspace.toml" + "'" } else { "" } }} "$@"

# The configured clang board trees `tidy` reads, one per line (the workspace's `just tidy` collects them)
tidy-trees:
    #!/usr/bin/env bash
    set -euo pipefail
    for b in feather pico pico2w picow pico2 rp2350b; do
        d=$(KVASIR_COMPILER=clang KVASIR_LIBS=llvm just --justfile "{{ source_file() }}" --set board "$b" --evaluate build_dir)
        [ ! -f "$d/compile_commands.json" ] || echo "$d"
    done
