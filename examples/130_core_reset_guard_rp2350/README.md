# 130_core_reset_guard_rp2350

RP2350 only. Consider a reset of core 0 alone, an `AIRCR.SYSRESETREQ` written while core 1 keeps reading flash. It
can come from the image itself, from third-party code or from a debugger. `Kvasir::CoreResetGuard` (chip_rp2350
`src/chip/CoreResetGuard.hpp`) stops core 1 and DMA before the boot ROM touches the QMI. This example shows what core 1
read from flash in that window, with and without the guard.

## Why

SYSRESETREQ is a warm reset of the core that asks for it. Core 1 and DMA run on. Core 0's boot ROM then sets up the QMI
for its own flash boot, while core 1 is still reading through it: without the guard core 1 reads wrong words (byte
patterns such as `0xcccccccc`) through both the cached and the uncached view until it is parked, and a log record
formatted on core 1 from a flash table carries them into the log. The image cannot help it: the window is over before
its first instruction runs.

## What it shows

- **`Kvasir::CoreResetGuard`, on by default for every image that starts core 1**: `Kvasir::Startup::SecondaryCore`
  arms it before it launches core 1 (no line of its own in the list; `Kvasir::Startup::NoCoreResetGuard` in the
  SecondaryCore's list opts out; a RAM_ONLY image goes without). Its `runtimeInit` arms the boot ROM's watchdog boot vector
  (RP2350 datasheet 5.2.4: SCRATCH4..7) with a 68-byte RAM routine (`KVASIR_RAM_FUNC_ATTRIBUTES`, checked at every
  link by `check_ram_funcs.py`).
- **`Kvasir::CoreResetGuard::armed()` says whether the vector is set**: `XG|BOOT` logs it now (`guard armed now`)
  and as it was at the reset before (`at the reset`, latched just before `xgRequest`'s SYSRESETREQ).
- **What the routine does.** The ROM calls it on every non-POR/BOR reset, after "Generate Boot Random" and before
  "Prepare for Image Boot" (Table 462). The routine:
  - aborts every DMA channel if DMA is out of reset;
  - puts core 1 back into the ROM's holding pen (PSM FRCE_OFF.PROC1 set and released);
  - returns, as 5.2.4 allows.

  The ROM then boots flash with nothing else on the QMI. The ROM keeps its stack in boot RAM before it boots an image,
  so the routine and its stack (the image's initial one) are as the image left them.
- **Core 1's record.** Core 1 runs a loop from RAM, so its own fetches never touch the flash. It reads a 64 KiB table
  in flash, through the cached view and the uncached one in turn, and checks every word. The first wrong word of a boot
  goes to `.noInit`, with its address, its value and the TIMER0 count. The next boot takes the record before it starts
  core 1 again (`TakeRecord`, ahead of `Core1` in the list), logs it, and keeps it in `xgLast` for host scripts. A
  record counts only behind its check word `xgMagic`: after a power-on or a reset by the RUN pin (`kvasir_bench.py
  reset --line` through a Kvasir probe) SRAM holds random words, and the boot starts with an empty record and boot 1
  (`XG|BOOT|1|...|junk=0`) instead of logging them.
- **Debugger resets and downloads stay as they were.** The chip's pre-reset commands clear SCRATCH4 first (chip_rp2350
  `cmake/chip.cmake`, which feeds the J-Link scripts and the printer). A download overwrites the RAM the vector points
  at. The printer's stall recovery clears SCRATCH4 too.
- **Not covered, said so:**
  - The RCP salt fault (the ROM seeds both cores' salts before the vector) is not covered.
  - The reset cause is unchanged: such a reset reports what `PM::resetCause()` says without the guard.

## Run it

```
kvasir_bench.py flash build 130_core_reset_guard_rp2350_sanitize
kvasir_bench.py poke build 130_core_reset_guard_rp2350_sanitize xgRequest 2   # SYSRESETREQ, guard disarmed
kvasir_bench.py poke build 130_core_reset_guard_rp2350_sanitize xgRequest 1   # SYSRESETREQ, guard armed
kvasir_bench.py ub build 130_core_reset_guard_rp2350_sanitize
```

## Wiring

None.

## Expected log

Feather RP2350, `130_core_reset_guard_rp2350_sanitize`. The first line follows `xgRequest 2`, the second `xgRequest 1`:

```
XG|BOOT|<n>|guard armed now=true|at the reset=0|junk=516|first at 0x1000fa08 got 0x22225253 expected 0xe10b5253|timer 1 alive 82|rounds 1172
XG|BOOT|<n>|guard armed now=true|at the reset=1|junk=0|first at 0x00000000 got 0x00000000 expected 0x00000000|timer 0 alive 4489485|rounds 1173
XG|ALIVE|rounds 262|junk 0
```

`at the reset` is 2 after a reset the image did not ask for (a debugger's). `alive` is core 1's last TIMER0 count:

- **With the guard,** it is the old boot's count, from the moment of the reset.
- **Without it,** core 1 ran on into the new boot, on a TIMER0 count that had started again, and its first wrong word came 1 µs
  into that new timebase.
