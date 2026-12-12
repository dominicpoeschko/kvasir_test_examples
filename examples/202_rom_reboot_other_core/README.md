# 202_rom_reboot_other_core

The boot ROM's reboots in an image that runs code on both cores (`chip/rp_common/BootromReboot.hpp`). Every ROM reboot
masks the calling core's interrupts (201_rom_reboot_masked) and then stops the other core
(`Rp::stopForRomReboot()` -> the chip's `Port::StopOtherCore`, the step the fatal path takes): core 0 resets core 1
into the boot ROM, and core 1 parks core 0 in its NMI. After that, no handler on either core can feed the watchdog
while the boot ROM waits the 1 ms for it.

Each boot puts a health supervisor (1 ms tick) on one core and reboots from the other. That makes twelve reboots: the
four pairs of calling core and NORMAL / FLASH_UPDATE, three times each (RP2040: NORMAL only, from both cores). Each boot
judges the reboot before it. It judges itself: `ROMCORE|DONE|ok=..|fail=..`.

## What it shows

- **A reboot from core 0 while core 1 runs the supervisor** (core 1's own SysTick, 166's tick: TIMER0 belongs to
  core 0's list). Core 1 is reset before the ROM call. Without that, core 1's turn inside the boot ROM's millisecond
  feeds the watchdog, core 0's `loop` check starves while core 0 is parked in the ROM, and the supervisor's panic on
  core 1 reboots NORMAL. A FLASH_UPDATE comes back as a NORMAL boot: 201's failure, from the other core.
- **A reboot from core 1 while core 0's TIMER alarm runs the supervisor.** Core 0 is parked in its NMI
  (`Multicore::Core0Park`, armed by `SecondaryCore`). Without that the reboot never comes: core 0's main loop still
  beats, so nothing starves, and the supervisor feeds the watchdog for as long as the board runs, while core 1 waits in
  the boot ROM. Core 0 notices after `core1RebootBound` (2 s), counts a failure and reboots itself so the tour goes on.
- **RP2350:** the supervisor's tick counts its turns inside the boot ROM's countdown (`Watchdog::remainingTicks() <=
  1000`, as in 201), and `Bootrom::bootInfo().bootType` names the reboot the boot ROM saw.
- **One `Health::Supervisor` serviced from either core.** Both cores have a 1 ms tick; only the one the boot chose
  calls `service()`, so `service()` never runs on two cores at once.
- On a fatal path the other core is now stopped twice: by the panic dispatch, then by the reboot. That is harmless (a
  second reset of core 1; `Core0Park::park()` finds core 0 parked already). 157_safe_state shows it unchanged.

## Wiring

None.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=202_rom_reboot_other_core_sanitize   # build_pico for the Pico
python3 $K printer start $B $T
python3 $K flash $B $T
python3 $K wait-for $B $T 'ROMCORE\|DONE' --timeout 200
python3 $K ub $B $T
python3 $K printer stop $B $T
```

## Expected log

Feather RP2350, `202_rom_reboot_other_core_sanitize` (2026-11-03), `ok=60|fail=0`, `kvasir_bench.py ub` = 0. The
first three reboots; the rest look the same:

```
ROMCORE|CHECK|1|core 0|normal|the supervisor's tick runs before the reboot|ok
ROMCORE|STEP|1|normal reboot from core 0, supervisor on core 1, 300 turns so far
boot: test_examples(... 202_rom_reboot_other_core_sanitize ...) reset cause: watchdogTimer
ROMCORE|CHECK|1|core 0|normal|the reboot was a watchdog reset|ok
ROMCORE|CHECK|1|core 0|normal|no check starved while the boot ROM waited|ok
ROMCORE|SEEN|1|supervisor turns in the boot ROM's countdown 0|boot type 0x00
ROMCORE|CHECK|1|core 0|normal|no supervisor turn ran in the boot ROM's countdown|ok
ROMCORE|CHECK|1|core 0|normal|the boot ROM booted the reboot's type|ok
ROMCORE|CHECK|2|core 1|normal|the supervisor's tick runs before the reboot|ok
ROMCORE|STEP|2|normal reboot from core 1, supervisor on core 0, 299 turns so far
ROMCORE|CORE1|calling the reboot
boot: test_examples(... 202_rom_reboot_other_core_sanitize ...) reset cause: watchdogTimer
ROMCORE|CHECK|2|core 1|normal|the reboot was a watchdog reset|ok
ROMCORE|CHECK|2|core 1|normal|no check starved while the boot ROM waited|ok
ROMCORE|SEEN|2|supervisor turns in the boot ROM's countdown 0|boot type 0x00
ROMCORE|CHECK|2|core 1|normal|no supervisor turn ran in the boot ROM's countdown|ok
ROMCORE|CHECK|2|core 1|normal|the boot ROM booted the reboot's type|ok
ROMCORE|CHECK|3|core 0|flash update|the supervisor's tick runs before the reboot|ok
ROMCORE|STEP|3|flash update reboot from core 0, supervisor on core 1, 300 turns so far
boot: test_examples(... 202_rom_reboot_other_core_sanitize ...) reset cause: watchdogTimer
ROMCORE|SEEN|3|supervisor turns in the boot ROM's countdown 0|boot type 0x04
...
ROMCORE|DONE|ok=60|fail=0
```

The Pico (RP2040) expects `ok=36|fail=0` (per reboot: the tick check, the watchdog reset, no starvation). Built only
so far.

### The same tour with the mask alone (the other core not stopped)

The same image against `BootromReboot.hpp` with `Core::maskIrqs()` but without the stop (Feather, same day):
`ok=45|fail=27`, ub 0. Every reboot from core 0 had a turn of core 1's supervisor in the countdown, a starved `loop`
and a panic, and its FLASH_UPDATEs came back NORMAL. No reboot from core 1 came at all:

```
ROMCORE|STEP|1|normal reboot from core 0, supervisor on core 1, 301 turns so far
boot: ... reset cause: watchdogTimer
the run before this one ended in a panic: health check starved, PC=0x00000000, detail 0, at 1357762 us (1 since the last report)
health: the run before this one starved check 'loop' (#0): silent 1001 ms, allowed 1000 ms, 1357 ms after boot; ...
ROMCORE|CHECK|1|core 0|normal|no check starved while the boot ROM waited|FAIL
ROMCORE|SEEN|1|supervisor turns in the boot ROM's countdown 1|boot type 0x00
ROMCORE|CHECK|1|core 0|normal|no supervisor turn ran in the boot ROM's countdown|FAIL
ROMCORE|STEP|2|normal reboot from core 1, supervisor on core 0, 299 turns so far
ROMCORE|CORE1|calling the reboot
ROMCORE|CHECK|2|core 1|normal|core 1's reboot came|FAIL
ROMCORE|CHECK|2|core 1|normal|no supervisor turn ran in the boot ROM's countdown|FAIL
ROMCORE|STEP|2|core 1 called the reboot; core 0 reboots instead
...
ROMCORE|DONE|ok=45|fail=27
```
