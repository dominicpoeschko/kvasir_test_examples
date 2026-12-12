# 206_flash_op_record

Every flash erase and program records itself while it runs, and is timed (chip_rp_common `FlashOps.hpp`). Callers mask
interrupts around an operation, because XIP is off: nothing may run from flash. So an operation that takes too long
starves the watchdog's feed, and before this its reset left no trace.

Now the operation is written to `.noInit` before it starts and cleared when it ends. The next boot's report names the
operation a reset caught (the chip's line, `Port::StartNotes`), and so does `Kvasir::Flash::opInFlightAtBoot()`.
`Kvasir::Flash::opTimes()` says how long each operation kept interrupts masked. `Bootrom::explicitBuy` is recorded the
same way, as kind `explicit_buy` (199 runs it).

## What it shows

A tour across three boots, kept in `.noInit`:

1. **Timing**: a sector erase and a one-page program, each under an `IrqGuard` around `Bootrom::flashErase` /
   `flashWrite`. `opTimes()` gives the last operation, and the longest with its kind and offset (the erase).
   `opInFlightAtBoot()` gives the same answer after this boot's own operations: the first call, or this boot's first
   operation, takes the previous run's record out of `.noInit` before it is overwritten. Then the watchdog is armed to
   bite a third of the way into a 15-page program (`LOAD` from the measured page time), with interrupts masked, as
   every caller does.
2. **After the bite**:
   - the boot report's warning line names the program;
   - `opInFlightAtBoot()` returns it (kind, offset, size, its start on the TIMER), and the same again at a second call;
   - the reset cause is the watchdog;
   - an erase that ends is timed, and the boot's answer stays the previous run's.

   Then a clean reboot outside any operation.
3. `opInFlightAtBoot()` is none: the run before ended every operation it began.

The flash used is the seventh sector from the end. For an image a decryption stage loads (picotool's, for an encrypted
image), the stage loads over all of SRAM, `.noInit` included, so the record never reaches the next boot. The timing
works there too. Each operation costs two TIMER reads and a few stores. An image that never writes flash pays the boot
report's look at the record: 01_blink release +80 B code, +57 B RAM.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build_pico2w; T=206_flash_op_record_sanitize
python3 $K printer start $B $T && python3 $K flash $B $T && python3 $K wait-for $B $T 'FLASHOP\|DONE' --timeout 100
python3 $K ub $B $T; python3 $K printer stop $B $T
```

Keep one printer for the tour. The steps wait for the printer's read of the image (`AnnouncedReset::waitForPrinter`,
then 500 ms) before writing flash, and announce each reset.

Ran on the Pico 2 W (Base Black, an RP2350 A2) on 2026-11-04, clang sanitize: `FLASHOP|DONE|ok=9|fail=0`, ub 0. The
gcc trees and the Pico tree build it; the Pico run is owed.

Since 2026-11-05 every flash operation also arms the watchdog boot vector (`FlashBusyBoot.hpp`, 211), so the bite runs
its routine and one more reset follows. The reset cause stays `watchdogTimer` because the routine carries REASON
across. Without the carry, this tour's "this boot came from the watchdog" check reads `watchdogForce` and fails. Rerun
on the same board on 2026-11-05, clang sanitize: `FLASHOP|DONE|ok=9|fail=0`, ub 0. The page program was over when the
routine came: 2 status reads (status 0x02, the write-enable latch of the next page still set). That run printed the
second boot line in its first wording; the line above is the current one.

## Expected log

```
FLASHOP|START|a reset in a flash operation before this boot: none
FLASHOP|TIMES|after the erase|last 1361µs|longest 1361µs (erase at 0x003f9000)
FLASHOP|CHECK|the erase timed: the longest so far, at its offset|ok
FLASHOP|TIMES|after one page|last 594µs|longest 1361µs (erase at 0x003f9000)
FLASHOP|CHECK|the page program timed, shorter than the erase|ok
FLASHOP|CHECK|opInFlightAtBoot() the same after this boot's operations|ok
FLASHOP|ARM|a 3840 B program at 0x003f9100, the watchdog in 2970 us
boot: test_examples(...) reset cause: watchdogTimer
boot: the previous run was reset in a flash program of 3840 B at flash offset 0x003f9100, which it began 1203483 us into its boot
boot: after that reset the watchdog boot vector read the flash's status 2 times until it was ready (2: at once; status 0x02), then reset the chip once more
FLASHOP|IN_FLIGHT|program of 3840 B at 0x003f9100, begun 1203483 us into its boot
FLASHOP|CHECK|this boot came from the watchdog|ok
FLASHOP|CHECK|opInFlightAtBoot(): the program the watchdog bit in|ok
FLASHOP|CHECK|the same at a second call|ok
FLASHOP|TIMES|after an erase that ends|last 33619µs|longest 33619µs (erase at 0x003f9000)
FLASHOP|CHECK|this boot's erase timed|ok
FLASHOP|CHECK|and the previous run's record still the boot's answer|ok
FLASHOP|CHECK|after a clean reset: no operation in flight|ok
FLASHOP|DONE|ok=9|fail=0
```

The first erase found the sector already blank and took 1.4 ms on this board's flash. Erasing the written sector took
33.6 ms. The boot after the bite read its image normally: the flash had finished the interrupted page by then.
