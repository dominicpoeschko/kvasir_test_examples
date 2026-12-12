# 222_chain_image

A running image hands the chip to another image through the boot ROM's `chain_image` (RP2350 datasheet 5.4.8.2). That
is the last act of a firmware that starts its loader, or of a loader that starts the firmware it has checked. Here the
image chains itself: the window is the flash from byte 0, where the boot ROM finds this very image again. RP2350 only.

## What it shows

A tour across three runs, kept in `.noInit`:

1. **Before the chain**:
   - `Picobin::walk` over the flash finds the IMAGE_DEF.
   - `Walker::loadTargets()` is none: there is no LOAD_MAP, the image runs in place, and chain_image copies nothing
     over RAM. A caller checks this before it hands a window to the ROM, so the copy cannot reach what still has
     to run.
   - `Bootrom::chainImageOrReboot(window, size, workarea)` (chip_rp_common `ChainImage.hpp`) announces the reset,
     stops interrupts and the other core, resets DMA and PIO, turns the MPU off, takes SHA-256 out of reset and
     claims the boot locks. It then calls the ROM from a RAM function.
   - The work area (3264 B, 3064 needed) is a static buffer in SRAM. That is safe here because nothing is copied.
     aps's loader uses USB DPRAM instead, which no load map writes.
2. **The chained run**: BOOT_INFO's boot type carries the CHAINED flag (0x80). No reset came in between: the run
   counter in `.noInit` counted on. The run waits for the printer before it goes on: no reset came for the printer
   to see, and a run that reboots at once passes unread otherwise. Then a normal reboot.
3. **After the reboot**: the boot type is the plain one again.

Seen on the board: the chained run's boot line names the reset cause of the run before ("coreReset"). No reset came
in between, so the reset registers still hold the old cause.

Not shown: `RebootFlags::rebootTypeRamImage`, the ROM's reboot into an image already in SRAM (BOOTSEL when none is
there). It needs a second image placed in RAM, which this example does not have; aps's chained loader restarts
through it.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build_pico2w; T=222_chain_image_sanitize
python3 $K printer start $B $T && python3 $K flash $B $T && python3 $K wait-for $B $T 'CHAIN\|DONE' --timeout 40
python3 $K ub $B $T; python3 $K printer stop $B $T
```

Ran on the Pico 2 W (Base Black, an RP2350 A2) on 2026-11-16, clang sanitize: `CHAIN|DONE|ok=6|fail=0`, ub 0.

## Expected log

```
CHAIN|CHECK|Picobin::walk: the flash holds this image's IMAGE_DEF|ok
CHAIN|CHECK|Walker::loadTargets(): none - no LOAD_MAP, the chain copies nothing over RAM|ok
CHAIN|BOOT_INFO|before the chain|run 1|boot type 0x00|chained false
CHAIN|CHECK|this run was not chained|ok
CHAIN|GO|window 0x10000000 + 0x400000|work area 3264 B
boot: test_examples(...) reset cause: coreReset
CHAIN|BOOT_INFO|after the chain|run 2|boot type 0x80|chained true
CHAIN|CHECK|BOOT_INFO: the boot type carries the CHAINED flag|ok
CHAIN|CHECK|no reset between: the run counter in .noInit counted on|ok
boot: test_examples(...) reset cause: watchdogTimer
CHAIN|BOOT_INFO|after a normal reboot|run 3|boot type 0x00|chained false
CHAIN|CHECK|the CHAINED flag gone again|ok
CHAIN|DONE|ok=6|fail=0
```
