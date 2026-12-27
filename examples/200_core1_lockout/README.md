# 200_core1_lockout

Core 0 erases and programs the flash while core 1 runs from it. Nothing wired; RP2040 and RP2350. It judges itself:
`LOCKOUT|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::Multicore::Core1Lockout`** (`chip/rp_common/Multicore.hpp`): every XIP-off stretch of a multicore image
  holds core 1 out of the flash. `Flash::XipDisabler` owns a `Core1Lockout::Guard`, so every user is covered:
  `Flash::Region` (erase, program), `Bootrom::flashErase/flashWrite`, BootInfo's `loadPartitionTable` and
  `explicitBuy`, `Qmi`, the RP2040's `flash_do_cmd`. Core 0 forces core 1's copy of IO_IRQ_QSPI (IO_QSPI PROC1_INTF);
  core 1 routed that line to its NMI at its entry (RP2040 SYSCFG PROC1_NMI_MASK, RP2350 EPPB NMI_MASK0), and its NMI
  handler waits in RAM until core 0 lets go. The SIO FIFO and the doorbells stay the application's.
- Core 1 here runs from flash on purpose: its loop is not `KVASIR_CORE1_CODE`, and it reads a table through the
  uncached XIP window, checking every word. Ten rounds of erase + program + read back: 20 lockouts, every one
  answered, no wrong word on core 1. Core 1 measures the longest gap between its passes: it covers each erase (it
  stood still for the whole erase), and without a flash write it is a few microseconds.
- **Interrupts masked on core 1** (PRIMASK): it is locked out all the same - an NMI ignores PRIMASK (RP2350 datasheet
  3.2.1). A FIFO-interrupt lockout (pico-sdk's `multicore_lockout`) waits for such a core.
- **Nesting**: a `Guard` around a flash write is one lockout, the write's own Guard inside it none.
- **Core 1 asking**: a `Guard` on core 1 takes nothing (`held()` false); core 0's lockout is one-way. A flash
  operation on core 1 is therefore refused: `Flash::XipDisabler` panics there, in every build, before XIP goes off; the
  panic's address is in the flash function that was called. Hand the write to core 0. (Not run here: a panic ends the
  run.)
- `Core1Lockout::lockouts` / `unanswered` count the lockouts: an unanswered one is a core 1 that did not park within
  about a millisecond (halted by a debugger, in lockup) - core 0 goes on, since such a core fetches nothing.
- The `release` variant writes `lockoutResult` {done 0x600dd0e5, ok, fail} for `kvasir_bench.py peek`.

## Expected log

Pico 2 W, `200_core1_lockout_sanitize` (erase times vary from boot to boot; a sector that is blank already takes a
millisecond or two):

```
boot: test_examples(... 200_core1_lockout_sanitize/size Clang-23.1.7) reset cause: coreReset
LOCKOUT|CHECK|core 1 runs (from flash)|ok
LOCKOUT|CHECK|core 1 armed its lockout at its entry|ok
LOCKOUT|QUIET|20826 passes in 20ms|longest gap 4µs
LOCKOUT|CHECK|core 1 reads its flash table on and on|ok
LOCKOUT|ERASE|round 0|1419µs|core 1's longest gap 1448µs
LOCKOUT|ERASE|round 1|38268µs|core 1's longest gap 38298µs
...
LOCKOUT|ERASE|round 9|38346µs|core 1's longest gap 38378µs
LOCKOUT|ROUNDS|10|lockouts 20|unanswered 0|core 1 passes 27933 errors 0
LOCKOUT|CHECK|every erase and every program locked core 1 out, and it answered|ok
LOCKOUT|CHECK|the sector reads back each round's page|ok
LOCKOUT|CHECK|core 1 read every flash word right|ok
LOCKOUT|CHECK|core 1 stood still through each erase|ok
LOCKOUT|CHECK|and runs undisturbed otherwise (its quiet gap a tenth of an erase)|ok
LOCKOUT|CHECK|core 1 masks its interrupts|ok
LOCKOUT|MASKED|erase 37878µs|core 1's longest gap 37909µs
LOCKOUT|CHECK|a core 1 with PRIMASK set is locked out too (NMI)|ok
LOCKOUT|CHECK|core 1 unmasks|ok
LOCKOUT|CHECK|nested: a Guard inside an outer one|ok
LOCKOUT|CHECK|the outer Guard still holds after the erase|ok
LOCKOUT|CHECK|one lockout for the outer Guard, none for the nested ones|ok
LOCKOUT|CHECK|a Guard on core 1 takes no lockout|ok
LOCKOUT|CHECK|core 1's table still right at the end|ok
LOCKOUT|DONE|ok=16|fail=0
```

The erase time is the flash operation's own (`Flash::opTimes()`), and core 1's gap covers all of it, about 30 µs longer.
A stopwatch around `eraseSector()` is not that time: every flash write counts clk_sys against the crystal first
(`Clocks::xipTimingTrusted()`, about 0.25 ms), and core 1 still runs then. Core 0 waits for two more passes of core 1
before it reads the gap - the pass the lockout held has not ended when the erase returns (without that wait 9 of 10
rounds read a 5 µs gap).

Run before with that stopwatch, on the Feather RP2350 (erases of ~67 ms) and the Pico (RP2040, ~35 ms): the same checks,
also in gcc sanitize and clang `release` (`peek ... lockoutResult --typed`: `{done = 1611518181, ok = 16, fail = 0}`,
1611518181 = 0x600dd0e5), 0 sanitizer reports.

**Without the lockout** (`Lockout::disarm()` at the top of main, a counter-run): the first erase stops the chip - no
further line, the watchdog resets it (`reset cause: watchdogForce`) and every boot ends at its first erase; the QMI
is left stuck (`chip B T qmi`: BUSY 1, EN 1), and since every boot runs that image again, `qmi --recover` does not
bring the probe's flash downloads back. The way out is a boot that runs no image: the boot ROM's one-shot BOOTSEL
through the watchdog (RP2350 datasheet 5.2.4.1: SCRATCH4 `0xb007c0d3`, SCRATCH5 `0xfffffffe`, SCRATCH6 `2`, SCRATCH7
`0xb007c0d3`, poked through the printer, then PSM.WDSEL and WATCHDOG.CTRL.TRIGGER as `--recover` writes them), then
`flash`.

## Run it

```bash
python3 Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build 200_core1_lockout_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for test_examples/build 200_core1_lockout_sanitize 'LOCKOUT\|DONE' --timeout 20
```
