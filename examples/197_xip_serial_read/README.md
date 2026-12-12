# 197_xip_serial_read

What chip_rp_common's `XipReadMode::apply()` (`XipControl.hpp`) does with the serial 03h Read Data the RP2350's boot
ROM leaves after it has loaded a RAM image from flash (M0_RFMT 0x00001000, M0_RCMD prefix 0x03). 03h has no dummy
cycles and is rated for a slow clock only (fR: 50 MHz W25Q128JV, 80 MHz PY25Q128HA), while `apply()` writes the
full-clock timing (up to 100 MHz SCK). `apply()` therefore turns 03h into 0Bh Fast Read: the same transfer with 8 dummy
clocks, rated for the full SPI clock, no mode set in the flash. RAM_ONLY, RP2350_ONLY. It judges itself:
`XIPSERIAL|DONE|ok=..|fail=..`.

A RAM image the probe starts inherits the read mode of the flash image that ran before (continuous EBh), so the
example puts the QMI into the boot ROM's state itself: `Flash::XipDisabler::disable()` (the ROM's `flash_exit_xip` takes
the flash out of continuous mode), then 03h by hand. Nothing in the image fetches from flash, so the QMI is idle
whenever its format changes.

## What it shows

- **The reference**: the first 1 KiB of flash read through the uncached XIP window (`XipReadMode::xipNoCacheBase`,
  one QMI transfer a word) in 03h at `XipReadMode::timingAtClkRef` (clkdiv 4: 37.5 MHz at 150 MHz, inside fR).
- **03h at the full timing**, what `apply()` left alone before: how many bytes differ from the reference, and how many
  of them are byte 0 of a word (the first byte of the transfer). Informative, not judged: it depends on the flash and
  the board (none on the Feather at 75 MHz).
- **`apply(fullTiming)` on 03h**: M0_RFMT 0x00021000 (DUMMY_LEN 8 bits), prefix 0x0b, the full timing written, and the
  reads equal the reference.
- **A second `apply()`** (what `Flash::XipDisabler::enable()` does after every flash write) leaves 0Bh as it is and
  still reads right.

## Expected log

Feather RP2350, `197_xip_serial_read_sanitize` (2026-11-02, clang and gcc, 4 runs each clang, `kvasir_bench.py ub` = 0):

```
boot: test_examples(...) reset cause: coreReset
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
XIPSERIAL|START|M0_TIMING 0x40002202|M0_RFMT 0x000482a8|M0_RCMD 0x0000a0eb
XIPSERIAL|REFERENCE|first words 0x20078e58 0x10000659|0 of 256 words erased
XIPSERIAL|CHECK|the flash holds data to compare (not erased)|ok
XIPSERIAL|03H_FULL_TIMING|0 of 1024 bytes differ, 0 of them byte 0 of a word
XIPSERIAL|APPLIED|M0_TIMING 0x40002202|M0_RFMT 0x00021000|M0_RCMD 0x0000000b
XIPSERIAL|CHECK|apply() turned 03h into 0Bh (M0_RFMT 0x00021000, prefix 0x0b)|ok
XIPSERIAL|CHECK|apply() wrote the full timing|ok
XIPSERIAL|0BH_FULL_TIMING|0 of 1024 bytes differ
XIPSERIAL|CHECK|0Bh at the full timing reads what 03h reads at the slow one|ok
XIPSERIAL|CHECK|a second apply() leaves 0Bh as it is|ok
XIPSERIAL|CHECK|and still reads right|ok
XIPSERIAL|DONE|ok=6|fail=0
```

The REFERENCE words are whatever the flash holds (here the last flash image's vector table: initial SP, reset
vector). An erased flash fails the first check: flash any image first.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py
python3 $K flash test_examples/build 197_xip_serial_read_sanitize
python3 $K wait-for test_examples/build 197_xip_serial_read_sanitize 'XIPSERIAL\|DONE' --timeout 15
python3 $K ub test_examples/build 197_xip_serial_read_sanitize
```
