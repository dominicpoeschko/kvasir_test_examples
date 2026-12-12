# 211_flash_busy_boot

A reset in the middle of a flash erase must boot the image again, not leave the board in BOOTSEL (chip_rp_common
`FlashBusyBoot.hpp`). RP2350 only.

The boot ROM reads the flash once per boot and never asks whether the flash is ready. A sector erase goes on inside the
flash after the chip that started it was reset, and a busy flash answers no read. So the ROM finds no image and stays in
BOOTSEL, with an intact flash.

Every flash erase, program and `explicit_buy` therefore arms the watchdog boot vector while it runs
(`Flash::BusyBoot::Guard`). After a watchdog reset or a reset of the cores alone, the boot ROM calls the vector before
it touches the flash. Its routine (`Flash::BusyBoot::Detail::entry`, in RAM):

1. connects the QSPI pins;
2. cleans up the QMI's direct mode;
3. reads the flash's status register until it reads ready twice in a row;
4. resets the chip once more, with POWMAN moved onto the LPOSC first.

Its own reset would read as a forced one, so it carries the first reset's WATCHDOG REASON across (`PM::resetCause`,
`PM::resetKind` and `resetSources()` give the bite, not the routine's reset), and the next boot's report says what it
saw. A RUN-pin, power-on or brown-out reset clears the vector's scratch registers: there the board still ends in
BOOTSEL.

The same image also shows two smaller pieces from that change:

- `Bootrom::explicitBuy` keeps the watchdog on. The boot ROM's buy clears `WATCHDOG CTRL.ENABLE` first thing (pico-bootrom
  `s_varm_api_explicit_buy`), on every image, trial or not.
- `Picobin::Walker::footprint()` and `ParsedBlock::signerKeyHash` (chip/PicobinReader.hpp), over the image's own flash.

## What it shows

A tour across three boots, kept in `.noInit`:

1. **Before the bite**:
   - The walk over the image's own flash. `footprint()` is the IMAGE_DEF block alone and has no load map: the image
     runs in place, and an unsealed image names no bytes besides its blocks. `signerKeyHash` is none: the image is not
     signed. The host tests (chip_rp2350 `tests/picobin`) check both against picotool's sealed and signed images.
   - `explicitBuy()` with the watchdog armed: it returns 0, and the watchdog is still on.
   - A written sector's erase is timed (a blank one is over in about a millisecond). The sector is written again, and
     the watchdog is armed to bite a third of the way into its erase, with interrupts masked, as every caller does.
2. **After the bite** - that the image boots at all is the point:
   - `Flash::BusyBoot::atBoot()`: the routine read the status more than twice (the flash was still erasing), then ready.
   - Its reset found POWMAN on the LPOSC (`powmanOnLposc`). A watchdog reset that includes CLOCKS while POWMAN runs
     from clk_ref may disturb POWMAN's registers (RP2350 datasheet, SYSCFG AUXCTRL, Table 1435), so the routine sets
     AUXCTRL bit 0 first, as the boot ROM's reboot does. After a bite SYSCFG is still held in reset at the vector, so
     the routine takes it out of reset first.
   - The reset cause is `watchdogTimer` and the reset kind `watchdogTimeout`, not the routine's forced reset: a boot
     guard counts it as the hang it was. `resetSources()` has `reasonCarried`, TIMER, and no FORCE.
   - `opInFlightAtBoot()` names the erase (206), and the boot report has both lines.

   Then the sector is erased whole, and the board does a clean reboot.
3. **After the clean reboot**: `atBoot()` is none, and nothing is carried.

The sector used is the eighth from the end of flash. An image that writes flash pays the routine in RAM: 380 B on the
clang release build (428 B since the POWMAN step, 380 B before). An image that does not write flash pays only the 12 B `.noInit` word of the carried REASON and its
check in the first boot step: `01_blink` has no routine.

Not shown here: a reset of the cores alone (SYSRESETREQ) in the middle of an operation. A debugger can do it, but the
firmware cannot, since the core sits in the boot ROM's erase. The host test `reset_cause_test` checks the reset cause
for it (`core_reset`).

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build_pico2w; T=211_flash_busy_boot_sanitize
python3 $K printer start $B $T && python3 $K flash $B $T && python3 $K wait-for $B $T 'BUSYBOOT\|DONE' --timeout 120
python3 $K ub $B $T; python3 $K printer stop $B $T
```

Keep one printer for the tour. The steps wait for the printer's read of the image before writing flash
(`AnnouncedReset::waitForPrinter`, then 500 ms), and announce each reset.

Ran on the Pico 2 W (Base Black, an RP2350 A2) on 2026-11-05: clang sanitize and gcc-llvm sanitize both gave
`BUSYBOOT|DONE|ok=12|fail=0`, ub 0. The routine read the status 1322 and 1229 times. The final code ran again the same
evening (1392 reads).

The POWMAN step ran on the same board on 2026-11-06: clang sanitize and gcc-llvm sanitize both gave
`BUSYBOOT|DONE|ok=13|fail=0`, ub 0 (1452 and 1325 status reads, `powman on lposc true`; the log below). 206 still gives
`ok=9`. A negative control showed that the SYSCFG release is needed: the same image without it gave `ok=12|fail=1`.
There `powman on lposc false`, and the boot report warned that POWMAN was not on the LPOSC at that reset: a write to
AUXCTRL while SYSCFG is held in reset has no effect (the datasheet does not say).

A negative control on the same board does not show the failure. That was the same image built against a chip copy
whose guard never arms the vector, in a scratch tree. It booted again after the bite 3 times out of 3, ending
`ok=9|fail=3` (the three checks of the routine). With no recognisable contents, this boot ROM tries all 16 flash read
modes over a 4 KB search each (RP2350 datasheet, Table 463), and that outlasts the erase. The BOOTSEL cases come from
other boards (partitioned A/B images); there the guard was verified against them.

## Expected log

```
boot: test_examples(...) reset cause: coreReset
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
BUSYBOOT|FOOTPRINT|IMAGE_DEF at 0x110|footprint [0x110, 0x124)|load map false|signer key none
BUSYBOOT|CHECK|Walker::footprint(): this image's IMAGE_DEF block alone, no load map (it runs in place)|ok
BUSYBOOT|CHECK|ParsedBlock::signerKeyHash: none, the image is not signed|ok
BUSYBOOT|BUY|explicit_buy 0|watchdog on before true|after true
BUSYBOOT|CHECK|Bootrom::explicitBuy on an image that is no trial: 0, and the watchdog still on after it|ok
BUSYBOOT|ARM|a written sector's erase took 37789 us: the watchdog bites 12596 us into the next
BUSYBOOT|CHECK|the written sector's erase takes milliseconds: a bite a third in finds it busy|ok
boot: test_examples(...) reset cause: watchdogTimer
boot: the previous run was reset in a flash erase of 4096 B at flash offset 0x003f8000, which it began 1205375 us into its boot
boot: after that reset the watchdog boot vector read the flash's status 1452 times until it was ready (2: at once; status 0x00), then reset the chip once more
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
BUSYBOOT|AT_BOOT|1452 status reads|ready true|last status 0x00|powman on lposc true
BUSYBOOT|CHECK|booted after a bite in an erase: the watchdog boot vector's routine ran|ok
BUSYBOOT|CHECK|it found the flash still erasing, and waited until it read ready twice|ok
BUSYBOOT|CHECK|its reset found POWMAN on the LPOSC: SYSCFG out of reset for the AUXCTRL write|ok
BUSYBOOT|CHECK|the reset cause is the watchdog's timeout, not the routine's own forced reset|ok
BUSYBOOT|CHECK|and so the boot guard's reset kind (a hang counts)|ok
BUSYBOOT|SOURCES|chipResetEarlier|wdTimer|reasonCarried|hadRunLow
BUSYBOOT|CHECK|resetSources(): REASON carried across, TIMER and not the routine's FORCE|ok
BUSYBOOT|CHECK|opInFlightAtBoot(): the erase the watchdog bit in|ok
boot: test_examples(...) reset cause: watchdogTimer
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
BUSYBOOT|CHECK|after a clean reboot: no busy flash at boot|ok
BUSYBOOT|CHECK|and no REASON carried|ok
BUSYBOOT|DONE|ok=13|fail=0
```

The third boot reads `watchdogTimer` because `Chip::reboot()` is the boot ROM's reboot, which arms the watchdog's timer.
`hadRunLow` is the board's last chip-level reset, from before the tour (`chipResetEarlier`).
