# 164_runtime_standard

The boot report as a Startup entry, `Kvasir::Boot::Report<>` (`Kvasir_SDK/src/kvasir/Runtime/BootReport.hpp`), and the
runtime most images want as one list entry, `Kvasir::Runtime::Standard<Clock>` (`Runtime/Standard.hpp`). A tour
across one panic: boot 1 starts it and raises a `KVASIR_PANIC`, the default reaction records and reboots, boot 2
finds the record already reported and the boot guard's verdict on it. It judges itself: `RUNSTD|DONE|ok=..|fail=..`.

## What it shows

- **`Boot::Report<>` in the Startup list**: its `runtimeInit` is `Boot::logBoot(PM::resetCause())`, so the boot
  line - version, reset cause, and "the run before this one ended in ..." - is the first thing the image says,
  before `main` and its banner. `main` has no `logBoot`, and finds no panic or fault record left: the report took
  them. The other forms: `Boot::Report<Boot::ParsedLine>` (a `Reset cause: <cause>` line that host scripts parse,
  then the records; i2c_testing) and `Boot::ReportInMain` (a check-only entry for a main that reads the records
  itself first and reports by hand: 80, 96, 122).
- **`Runtime::Standard<Clock, Options>`**: `Fault::HandlerFor<>`, `StackProtector<>`, a
  `BootGuard::Guard<StandardGuardConfig, Clock>` (limit 3, healthy after 30 s) and `Boot::Report<>`, in that order.
  `Options` replaces any of them (`FaultHandler`, `StackProtector`, `GuardConfig` - `void` for no guard -,
  `Report`); `Standard<...>::Guard` names the guard for `report()`, `markHealthy()`, `plannedReset()`.
- **A group entry** (`StartUp/Entry.hpp`): a type with `using StartupEntries = brigand::list<...>;`. Startup and
  SecondaryCore run its members in its place - every phase, runtime hook, `Extends`, `Provides`/`Claims`, ISR and
  list rule is a member's. `Startup::Entries` is the list as it runs - the chip's own entries first (the RP chips'
  `Kvasir::Clocks::DegradedBoot<ClockSettings>`, `Startup::ChipEntries`); the example `static_assert`s it against the
  spelled-out list. A list without a group is the same type list as before: those images did not change.
- **The order rule `GuardBeforeReport`**: the guard reads the panic and fault records, the report takes them, so a
  guard after the report would judge every run healthy. Boot 2's check "the guard saw the panic before the report
  took it" is that order at work (`failure, 1 failed run(s) in a row (last: panic)`).

## What does not compile

`-DEXAMPLE164_GUARD_AFTER_REPORT` lists `Boot::Report<>` before the guard:

```
error: static assertion failed due to requirement 'check': a BootGuard::Guard after Boot::Report in a Startup list:
the report takes the panic and fault records before the guard reads them, so the guard would judge every run healthy
- list the guard before the report (Runtime::Standard does): core 0 - Kvasir::BootGuard::Guard<...>
```

## Wiring

None.

## Expected log

Feather RP2350 and Pico, `164_runtime_standard_sanitize` (2026-10-19; `kvasir_bench.py ub` = 0 on both). The guard's
line and the boot line come before the board banner; the first boot after a flash says whatever the run before it
left (here the guard still counted an earlier run's panic):

```
boot guard: fresh, 0 failed run(s) in a row (last: none), limit 3 (boot 1, 0 failure(s) in all)
boot: test_examples(...164_runtime_standard_sanitize...) reset cause: watchdog_force
board: Raspberry Pi Pico + W5500 (c001 breakout) (RP2040, 125 MHz, 2 MiB flash)
164_runtime_standard: reset cause watchdog_force: the tour starts
RUNSTD|CHECK|no record left for main|ok
164: on purpose
boot guard: failure, 1 failed run(s) in a row (last: panic), limit 3 (boot 1, 1 failure(s) in all)
boot: test_examples(...) reset cause: watchdog_force          (watchdog_timer on the RP2350)
the run before this one ended in a panic: KVASIR_PANIC, PC=0x10002511, detail 0, at ... us (1 since the last report)
board: Raspberry Pi Pico + W5500 (c001 breakout) (RP2040, 125 MHz, 2 MiB flash)
RUNSTD|CHECK|the report took the panic record before main|ok
RUNSTD|CHECK|the guard saw the panic before the report took it|ok
RUNSTD|DONE|ok=3|fail=0
```
