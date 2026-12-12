# 177_boot_guard_external

The boot-loop guard where the reset pin is an external watchdog. A board whose hang ends in a reset through the pin (a
supervisor chip on RUN) would see each such reset as "external" - neutral - and never reach the boot-loop limit. With
`countExternal` the guard counts it as a failed run. And because a reset through the pin powers the RP2350's SRAM down
(the guard's record with it), the state is mirrored into two flash sectors by a `restore()` / `mirror()` pair in the
guard's Config.

## What it shows

- **BootGuard `countExternal`**: a reset through the reset pin is `Failure::external` ("external reset (reset pin)"),
  counted like a watchdog hang up to the limit (3, "the policy runs"). A planned reset still wins.
- **BootGuard `restore(ResetKind)` / `mirror(State const&)`** (detected by `BootGuard::MirroredConfig`; one without the
  other does not compile): the state is kept in a `Kvasir::Flash::CellStore` too. `mirror()` gets every state the guard
  writes (the boot's judgement, `markHealthy()`, `plannedReset()`, `leaveSafeMode()`); `restore()` is asked only when the
  SRAM record is not valid, with the reset kind, and this one trusts its copy only after `ResetKind::external` - a
  boot-ROM update also loses SRAM, and its reboot is a watchdog timeout.
- **The chip difference**: on the RP2350 a pin reset loses SRAM (`restore external|from mirror yes`); on the RP2040 the
  SRAM record survives it (`restore not asked`) - the same count either way.
- **The guard's log level**: a boot with nothing failed before it is DEBUG (`Guard::quietBoot`), one after failed runs
  a WARN.
- **A RUN-pin reset and a debugger reset told apart** (chip_rp_common `ResetCauseRules.hpp`): POWMAN / VREG
  CHIP_RESET names only the last chip-level reset and cannot be cleared, so a debugger's SYSRESETREQ after a pin reset
  used to read `run_low` again. Each boot's first step writes a mark into WATCHDOG SCRATCH1, which every chip-level reset
  clears (RP2350) / the RUN pin, power-on and brown-out clear (RP2040): a boot that finds it knows CHIP_RESET is an
  earlier boot's. Then the cause is `core_reset` (`ResetKind::softwareRequest`, not counted), the BOOT line says `chip
  reset earlier`, and the check "a reset of the cores alone is not external" holds.

## Running it

The probe drives the pin: `kvasir_bench.py reset <build> 177_boot_guard_external_sanitize --line` (the probe's nRESET
must be wired to RUN; both bench boards have it). `kvasir_bench.py poke <build> <target> healthyRequest 1` marks the run
healthy (the count goes back to 0, `BGEXT|HEALTHY|mirror matches|0 in a row`); nothing else does - there is no
`healthyAfter`.

A plain `kvasir_bench.py reset <build> <target>` is J-Link's ordinary reset (AIRCR.SYSRESETREQ, a reset of the cores
alone): it must read `reset software request|chip reset earlier` and leave the count where it was.

Fixed traps (2026-10-21):

- One `reset --line` used to be **three** pin resets on the RP2350 (J-Link's reset type 2: pulse, then the vector catch
  the RUN pin had cleared with the debug port fails, VECTRESET (none on the M33), pulse again, connect under reset): the
  count stepped by 3. The printer now pulses the pin once itself (uc_log `JLink::pulseResetPin`): +1 on both chips.
- A plain `reset` after a pin reset read as `external` (CHIP_RESET keeps HAD_RUN_LOW, RP2350 datasheet Table 521), so
  with `countExternal` every debugger reset counted. Now `core_reset` (above).

## Expected log

`177_boot_guard_external_sanitize`, `kvasir_bench.py ub` = 0 on both boards. Feather RP2350 (probe Base Black), after
`poke ... healthyRequest 1`, three `reset --line` and a plain `reset` (2026-10-21):

```
BGEXT|HEALTHY|mirror matches|0 in a row
boot guard: failure, 1 failed run(s) in a row (last: external reset (reset pin)), limit 3 (boot 30, 25 failure(s) in all)
BGEXT|BOOT|30|failure|1 in a row|last external reset (reset pin)|reset external|chip reset this boot's|restore external|from mirror yes
boot guard: failure, 2 failed run(s) in a row (last: external reset (reset pin)), limit 3 (boot 31, 26 failure(s) in all)
...
boot guard: failure, 3 failed run(s) in a row (last: external reset (reset pin)), limit 3: the policy runs (boot 32, 27 failure(s) in all)
boot: ... reset cause: core_reset                                                (after the plain reset)
BGEXT|BOOT|33|neutral|3 in a row|last external reset (reset pin)|reset software request|chip reset earlier|restore not asked|from mirror no
BGEXT|CHECK|the boot's state mirrored once|ok
BGEXT|CHECK|the mirror holds what SRAM holds|ok
BGEXT|CHECK|a reset through the pin is a failed run|ok
BGEXT|CHECK|a reset of the cores alone is not external|ok
BGEXT|CHECK|quiet exactly without failed runs|ok
BGEXT|DONE|ok=5|fail=0
```

Pico RP2040 (probe EDU), `reset`, `reset`, `reset --line`, `reset`, `reset --line`, `reset --line`, `reset` after a
flash: the plain resets `neutral|... reset software request|chip reset earlier|restore not asked`, the pin resets
`failure|1 in a row` ... `3 in a row|... reset external|chip reset this boot's|restore not asked` (the RP2040's SRAM
survives the pin). The register behind it, read through the printer after the last plain reset: CHIP_RESET
(0x40064008) 0x00010000 = HAD_RUN still set, SCRATCH1 0x4B525345 (`Earlier`) - before the mark that boot read `run_low`.

Each boot ends with `BGEXT|DONE|ok=5|fail=0`. Wait for it with `kvasir_bench.py wait-for <build> <target>
'BGEXT\|DONE'`.
