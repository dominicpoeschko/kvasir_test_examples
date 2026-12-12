# 201_rom_reboot_masked

The boot ROM's reboots with a health supervisor that feeds the watchdog from a timer interrupt
(`chip/rp_common/BootromReboot.hpp`). The RP2350 boot ROM's `reboot()` writes the next boot's type and parameters into
watchdog SCRATCH2..7, loads the watchdog with the delay (1 ms) and waits for the reset in a WFI loop, with interrupts as
the caller left them (pico-bootrom `varm_apis.c`, `s_varm_hx_reboot`). `Bootrom::reboot()`, `rebootFlashUpdate()` and
`resetToUsbBoot()` mask interrupts right after the printer's announcement, so nothing runs in that millisecond. (In an
image with code on core 1 they also stop the other core: 202_rom_reboot_other_core.)

A tour of ten reboots, NORMAL and FLASH_UPDATE in turn (the RP2040: ten NORMAL ones, its `Bootrom::reboot()` being the
watchdog's immediate trigger). Each boot judges the reboot before it. It judges itself: `ROMREBOOT|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::Bootrom::reboot()` and `rebootFlashUpdate(windowBase)` under a supervisor in a 1 ms TIMER alarm.** The
  supervisor (`Health::Supervisor`, `period = 1ms`) runs in the interrupt and feeds the watchdog (500 ms) at every turn.
  At one turn a millisecond, a turn falls into the boot ROM's 1 ms countdown at almost every reboot (a 10 ms supervisor:
  about one in ten). With the mask, the reset still comes on the boot ROM's time.
- **What such a turn did before the mask.** Its feed reloads the watchdog to 500 ms. The main loop, parked in the ROM,
  stops beating, `loop` starves after 1000 ms, and the supervisor's reaction (`Health::StarvationReaction =
  OnStarvation::Panic`) panics. The panic reboots through `Bootrom::reboot()`, a NORMAL reboot that replaces the
  FLASH_UPDATE request in the scratch registers. On a partitioned board the boot ROM then does not launch an unbought
  TBYB image (pico-bootrom `varm_launch_image.c`: "NOT booting TBYB flagged image which isn't the flash update"), and
  the board comes back on its other partition with the update lost. The next boot of this example sees all of that:
  the starvation record, a supervisor turn counted inside the countdown and the wrong boot type.
- **RP2350: `Watchdog::remainingTicks()` (CTRL.TIME, microseconds, RP2350 datasheet Table 1359) read in the alarm.**
  The supervisor's own countdown never drops near 1 ms, so `<= 1000` with the tour's `rebooting` flag set is a turn
  inside the boot ROM's countdown. It counts in `.noInit`, and the next boot reads it.
- **RP2350: `Bootrom::bootInfo().bootType`** names the reboot the boot ROM saw: `0x00` NORMAL, `0x04` FLASH_UPDATE.
  `rebootFlashUpdate(Kvasir::Flash::xipBase)` names the image's own first byte, which is where a board without a
  partition table boots from.
- Each boot first checks that the alarm runs (at least 250 supervisor turns in the 300 ms before the reboot): a reboot
  that passes with a stopped alarm would prove nothing.

Not in the tour: `resetToUsbBoot()` (the board would stay in BOOTSEL) and the RP2040's ROM path. Both take the same
mask.

## Wiring

None.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py
python3 $K printer start test_examples/build 201_rom_reboot_masked_sanitize
python3 $K flash test_examples/build 201_rom_reboot_masked_sanitize
python3 $K wait-for test_examples/build 201_rom_reboot_masked_sanitize 'ROMREBOOT\|DONE' --timeout 150
python3 $K ub test_examples/build 201_rom_reboot_masked_sanitize
```

The tour needs the printer up from start to end: every reboot is announced, and each boot waits for the printer to come
back (`AnnouncedReset::waitForPrinter`) before it announces the next one.

## Expected log

Feather RP2350, `201_rom_reboot_masked_sanitize` (2026-11-03), `ok=50|fail=0`, `kvasir_bench.py ub` = 0. One NORMAL and
one FLASH_UPDATE reboot; the other eight look the same:

```
ROMREBOOT|CHECK|1|normal|the supervisor's alarm runs before the reboot|ok
ROMREBOOT|STEP|1|normal reboot, 299 supervisor turns so far
boot: test_examples(... 201_rom_reboot_masked_sanitize ...) reset cause: watchdogTimer
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
ROMREBOOT|CHECK|1|normal|the reboot was a watchdog reset|ok
ROMREBOOT|CHECK|1|normal|no check starved while the boot ROM waited|ok
ROMREBOOT|SEEN|1|supervisor turns in the boot ROM's countdown 0|boot type 0x00
ROMREBOOT|CHECK|1|normal|no supervisor turn ran in the boot ROM's countdown|ok
ROMREBOOT|CHECK|1|normal|the boot ROM booted the reboot's type|ok
ROMREBOOT|CHECK|2|flash update|the supervisor's alarm runs before the reboot|ok
ROMREBOOT|STEP|2|flash update reboot, 299 supervisor turns so far
boot: test_examples(... 201_rom_reboot_masked_sanitize ...) reset cause: watchdogTimer
ROMREBOOT|CHECK|2|flash update|the reboot was a watchdog reset|ok
ROMREBOOT|CHECK|2|flash update|no check starved while the boot ROM waited|ok
ROMREBOOT|SEEN|2|supervisor turns in the boot ROM's countdown 0|boot type 0x04
ROMREBOOT|CHECK|2|flash update|no supervisor turn ran in the boot ROM's countdown|ok
ROMREBOOT|CHECK|2|flash update|the boot ROM booted the reboot's type|ok
...
ROMREBOOT|DONE|ok=50|fail=0
```

The Pico (RP2040) expects `ok=30|fail=0`: per reboot, the alarm check, the watchdog reset and no starvation. Built
only so far.

### The same tour on the library without the mask

The same image built against `BootromReboot.hpp` without `Core::maskIrqs()` (Feather, same day) shows the race at
every reboot: `ok=25|fail=25`, ub 0. Every reboot had a supervisor turn in the boot ROM's countdown and a starved
`loop`, and all five FLASH_UPDATE reboots came back NORMAL:

```
ROMREBOOT|STEP|8|flash update reboot, 299 supervisor turns so far
boot: test_examples(... 201_rom_reboot_masked_sanitize ...) reset cause: watchdogTimer
the run before this one ended in a panic: health check starved, PC=0x00000000, detail 0, at 1887708 us (1 since the last report)
health: the run before this one starved check 'loop' (#0): silent 1001 ms, allowed 1000 ms, 1887 ms after boot; ...
ROMREBOOT|CHECK|8|flash update|the reboot was a watchdog reset|ok
ROMREBOOT|CHECK|8|flash update|no check starved while the boot ROM waited|FAIL
ROMREBOOT|SEEN|8|supervisor turns in the boot ROM's countdown 1|boot type 0x00
ROMREBOOT|CHECK|8|flash update|no supervisor turn ran in the boot ROM's countdown|FAIL
ROMREBOOT|CHECK|8|flash update|the boot ROM booted the reboot's type|FAIL
...
ROMREBOOT|DONE|ok=25|fail=25
```
