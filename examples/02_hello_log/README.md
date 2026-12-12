# 02_hello_log

Logging with uc_log over RTT: the six levels, the format syntax, the two lines every Kvasir
firmware starts with, and a rate-limited log. The Kvasir counterpart of `hello_world`.

## How logging works

There is no `printf` on the target. `UC_LOG_I("x = {}", x)` sends the *id* of the format
string and the raw argument bytes through a SEGGER RTT buffer in RAM. The build writes the
string table next to the `.elf` (`<target>_string_constants.json`); the host's
`uc_log_printer` reads RTT through the J-Link and formats the line. A log call costs a few
dozen cycles, and the text costs no flash.

## What it shows

- **Levels.** `UC_LOG_T/D/I/W/E/C`. The `release` variant has no logging at all; the others
  keep every level. `MIN_LOG_LEVEL` in CMake raises the floor per variant.
- **Formatting.** `std::format` syntax, evaluated on the host: `{}`, `{:#x}`, `{:#06x}`,
  `{:.2f}`. Integers, floats, bools, chars, `std::string_view`, and enums (printed by name:
  the tick line logs the mood twice on purpose, as the enum and through `moodName()`, whose
  exhaustive switch ends in `std::unreachable()`).
- **The first two lines.** `CMakeGitVersion::fullVersion` (which build is this) and
  `Kvasir::PM::resetCause()` (why did the chip start).
- **No `[[maybe_unused]]`** on a variable that exists only to be logged: the `release`
  variant's no-log macro still references its arguments, so the build stays warning-free.
- **`KVASIR_LOG_LIMITED`** with a `Kvasir::CountLimiter`: the first occurrence is logged,
  then the 2nd, 4th, 8th ..., each line saying how many were dropped.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
trace: the noisiest level ...
debug: values while developing
info: the normal running commentary
warn: ...
error: ...
crit: ...
integers: 42 -7 1000000
hex: 0xbeef 0x002a
floats: 3.14159 2.72
bool true char K string a string_view
system clock 150 MHz, crystal 12 MHz
tick 1 at 1s, mood curious (curious)
noisy event in tick 1
noisy event in tick 1 (+1 not logged)
noisy event in tick 1 (+2 not logged)
noisy event in tick 1 (+4 not logged)
...
```

## The printer's firmware check: the build id

Before it decodes a line the printer checks that the board runs the image whose strings it holds. Every image carries
the linker's build id (`--build-id=sha1`, a note at `_LINKER_build_id_` in flash), and the RTT backend copies its first
8 bytes into uc_log's boot words at boot, XOR the boot's RTT epoch (uc_log `detail/BuildId.hpp`). The printer compares that copy with the
note in the hex file: equal, and the check reads no flash. Its status line after a start, reset or flash (Feather and
Pico, sanitize, 2026-10-31):

```
firmware matches 02_hello_log_sanitize_flash.hex (build 6ab2d7b8, build id e28cd391bb06ff6d in RAM, built ...)
```

A board that runs another image has another id in RAM: the printer compares the flash and says
`⚠ the target does NOT run 02_hello_log_sanitize_flash.hex ...` (seen with 128_log_stress on the board).

```
kvasir_bench.py messages <build> 02_hello_log_sanitize --grep 'firmware'
kvasir_bench.py peek <build> 02_hello_log_sanitize uc_log_boot_words --typed   # [3] [4]: the copy, XOR [0]
```

## Two debugger resets: `reset` and `reset --line`

The reset-cause line depends on how the chip was started, and a debugger can start it two ways:

```
kvasir_bench.py reset <build> 02_hello_log_sanitize          # the probe's reset strategy (RP: AIRCR.SYSRESETREQ)
kvasir_bench.py reset <build> 02_hello_log_sanitize --line   # the probe's nRESET pin on RUN: a chip-level reset
```

- `--line` sends the printer's `{"cmd":"reset","line":true}`. The printer pulses the probe's reset pin once itself
  (uc_log `JLink::pulseResetPin`: JLINK_ClrRESET, 20 ms, JLINK_SetRESET) and connects again; the core runs at once.
  J-Link's own RESETPIN strategy is not used: on an RP2350 the pin resets the debug port too, the strategy's vector
  catch is lost, and it pulsed the pin three times for one request.
- It needs the probe's nRESET wired to the board's RUN pin.
- The printer's status log shows which reset it was: `Reset type: NORMAL` + `Reset device via AIRCR.SYSRESETREQ`, or
  `resetting target through its reset line` with no J-Link strategy lines after it.

Expected after `--line` (Feather RP2350, sanitize, `kvasir_bench.py ub` = 0):

```
Reset cause: run_low
```

A plain `reset` is a reset of the cores alone (SYSRESETREQ): `Reset cause: core_reset`. CHIP_RESET (RP2350 POWMAN,
datasheet 6.4 Table 521; RP2040 Table 192) records chip-level resets only and still names the `--line` before it; the
chip-reset mark in WATCHDOG SCRATCH1 (chip_rp_common `ResetCauseRules.hpp`) tells the boot that it is an earlier one.
