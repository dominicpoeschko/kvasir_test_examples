# 97_boot_loop_guard

A boot loop, caught: `Kvasir::BootGuard` (`Kvasir_SDK/src/kvasir/Runtime/BootGuard.hpp`). A tour across boots -
three panics in a row reach the guard's limit and its policy; a run that lasts its `healthyAfter` time resets the
count; a planned reboot is not counted; a watchdog hang is, twice in a row; a reset of the cores alone right after them
(a debugger's reset, or the image's own SYSRESETREQ) is not. It judges itself: `BOOTGUARD|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::BootGuard::Guard<Config, Clock>` in the Startup list**, right after the log backend. At every boot
  it judges the run before this one from the evidence that run left - the panic and fault records (either
  `CrashRecord` policy) and the chip's reset kind (`Kvasir::PM::resetKind()`) - **without taking it**, so
  the boot report after it (`Kvasir::Boot::Report<>`, listed after the guard) still reports the records; its own count lives in a CRC-checked `.noInit` record ("KBTG").
  It logs one line itself: `boot guard: failure, 3 failed run(s) in a row (last: panic), limit 3: the policy runs`.
- **The verdict table** (`Runtime/BootGuardRules.hpp`, host-tested): a panic or fault record is a failure (once, even
  with a watchdog reset), a planned reset is not, a watchdog timeout without a record is a hang, a power-on starts
  over (the total kept), an `OnLimit::Panic` reaction's own panic is not counted again.
- **The reaction at the limit, the late hook `LimitReaction`**: `template<> struct
  Kvasir::BootGuard::LimitReaction<Kvasir::Tag::User> { using type = Kvasir::BootGuard::OnLimit::SafeMode; };`
  (the table of hooks is in `kvasir/Port/Hooks.hpp`). `OnLimit::SafeMode` is a
  flag: `Guard::inSafeMode()`, `leaveSafeMode()`; `OnLimit::Log` (the default), `OnLimit::Panic`
  (`Panic::Cause::bootLoop`) and `OnLimit::Halt<Startup, Stop>` are the others (with a gated watchdog pass the
  `Health::Supervisor` as `Stop`: 144_boot_guard_halt).
- **`healthyAfter`** through the guard's `Hook::MainLoop` turn (`Guard::markHealthy()` by hand), and
  **`Guard::plannedReset()`** before a deliberate reboot: on the RP2350 the bootrom's reboot is a watchdog timeout,
  which the guard would count as a hang.
- **A reset of the cores alone after a watchdog reset is neutral on both chips**: `PM::resetKind()` says
  `softwareRequest`. The RP2350 clears REASON on SYSRESETREQ (RP2350 datasheet Table 1361, md l.64195); the RP2040
  keeps it (Table 569), and its first init step tells the reset apart by the CLOCKS block, which every watchdog and
  chip-level reset puts back on clk_ref / ROSC and SYSRESETREQ leaves on the image's sources (chip_rp_common
  `ResetCauseRules.hpp`; the reset cause reads `core_reset`). The guard has no knob or chip fact for it. The tour's
  boot after the second hang waits 4 s for a debugger reset (`BOOTGUARD|WAIT|...`), then resets the cores itself -
  the same AIRCR write.
- A reset nobody calls `reboot()` for (the hang step's watchdog) is announced to the log printer first,
  `AnnouncedReset::announce(stayAwayMs)`: on the RP2040 a probe access while the chip reboots parks core 0 in the
  boot ROM.

## Wiring

None.

## Running it

```
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=97_boot_loop_guard_sanitize   # build_pico: the Pico
python3 $K printer start $B $T
python3 $K flash $B $T
python3 $K wait-for $B $T 'BOOTGUARD\|WAIT' --timeout 120
python3 $K reset $B $T            # optional: the debugger's reset in the 4 s window (else the image's own)
python3 $K wait-for $B $T 'BOOTGUARD\|DONE' --from-now --timeout 30
python3 $K ub $B $T
python3 $K printer stop $B $T
```

## Expected log

Feather RP2350 and Pico, `97_boot_loop_guard_sanitize` (2026-10-04, the last three checks 2026-10-25 with the debugger's
reset and without; `kvasir_bench.py ub` = 0 on both):

```
boot guard: fresh, 0 failed run(s) in a row (last: none), limit 3 (boot 1, 0 failure(s) in all)
boot guard: failure, 1 failed run(s) in a row (last: panic), limit 3 (boot 1, 1 failure(s) in all)
BOOTGUARD|CHECK|loop1|verdict=failure|consecutive=1|total=1|ok
BOOTGUARD|CHECK|loop2|verdict=failure|consecutive=2|total=2|ok
boot guard: failure, 3 failed run(s) in a row (last: panic), limit 3: the policy runs (boot 3, 3 failure(s) in all)
BOOTGUARD|CHECK|loop3, at the limit|verdict=failure|consecutive=3|total=3|ok
BOOTGUARD|CHECK|SafeMode policy ran|...|ok
BOOTGUARD|CHECK|healthy after 2s|...|ok
boot guard: planned, 0 failed run(s) in a row (last: panic), limit 3 (boot 4, 3 failure(s) in all)
BOOTGUARD|CHECK|planned reboot not counted|verdict=planned|consecutive=0|total=3|ok
boot guard: failure, 1 failed run(s) in a row (last: watchdog, no record), limit 3 (boot 5, 4 failure(s) in all)
BOOTGUARD|CHECK|watchdog hang counted|verdict=failure|consecutive=1|total=4|ok
boot guard: failure, 2 failed run(s) in a row (last: watchdog, no record), limit 3 (boot 6, 5 failure(s) in all)
BOOTGUARD|CHECK|watchdog boot loop counted|verdict=failure|consecutive=2|total=5|ok
BOOTGUARD|WAIT|a debugger reset now, else SYSRESETREQ in 4s
boot guard: neutral, 2 failed run(s) in a row (last: watchdog, no record), limit 3 (boot 7, 5 failure(s) in all)
boot: ... reset cause: core_reset
BOOTGUARD|CHECK|cores-only reset after a watchdog reset not counted|verdict=neutral|consecutive=2|total=5|ok
BOOTGUARD|DONE|ok=9|fail=0
```
