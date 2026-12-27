# 163_reaction_panic_after

The `PanicAfter<N>` reactions and the `Call<&fn>` of a panic and of a fault, each named through its component's late
hook (the table of hooks is the header comment of `Kvasir_SDK/src/kvasir/Port/Hooks.hpp`). A tour across five
reboots: a register wait, a soft check and a health check each go on at their first event and panic at the second in
a row; those three failed runs bring the boot guard (limit 2) to its limit, where its `PanicAfter<2>` lets the first
boot go on and panics in the second; the last step is a fault. `AFTER|DONE|ok=..|fail=..`.

## What it shows

- **What "N in a row" counts**, per component (the table in `Port/Hooks.hpp`):
  - `Register::WaitPolicy` = `OnTimeout::PanicAfter<2>`: timeouts with no wait holding between them (every chip wait
    that holds starts the count again). The first returns its `WaitResult`, the second panics (`Cause::timeout`, the
    register's address as the detail).
  - `Check::SoftFailureReaction` = `OnSoftFailure::PanicAfter<2>`: the soft-check failures of this run. The first
    returns false, the second panics (`Cause::checkFailed`).
  - `Health::StarvationReaction` = `OnStarvation::PanicAfter<2>`: the starvations of this run. The first is an error
    line, the watchdog stays fed and the check gets a fresh window; the second is its crit line and the panic
    (`Cause::healthCheck`, the check's index).
  - `BootGuard::LimitReaction` = `OnLimit::PanicAfter<2>`: boots that start at the guard's limit. The first goes on,
    the second panics (`Cause::bootLoop`, the failed runs as the detail) - before `main`, from the guard's
    `runtimeInit`. Its own panic is not counted again, so `onPanic` clears the guard's record for that cause, or every
    next boot would be at the same count.
- **`Panic::PanicReaction` = `OnPanic::Call<&onPanic>`**: the record, then the application's `[[noreturn]]` function
  (it notes the cause in `.noInit` and reboots through `Chip::reboot()`).
- **`Fault::FaultReaction` = `OnFault::Call<&onFault>`**: the fault record and the clean-up, then the application's
  function (an `udf`; the next boot's report names the fault).

New with the completed reaction vocabulary (every name on every component). Host tests:
`Kvasir_SDK/tests/reactions_panic_after_tests.cpp`, `reactions_ignore_tests.cpp` (the two Calls).

## Wiring

None.

## Running it

The guard's count must start fresh (a power-on, or the poke), and the tour needs no hand after the flash:

```
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=163_reaction_panic_after_sanitize   # build_pico: the Pico
python3 $K printer start $B $T
python3 $K poke --stale-ok $B $T 'Kvasir::BootGuard::state$' 0
python3 $K flash $B $T
python3 $K wait-for $B $T 'AFTER\|DONE' --timeout 200
python3 $K ub $B $T
python3 $K printer stop $B $T
```

## Expected log

Feather RP2350 and Pico, `163_reaction_panic_after_sanitize` (2026-10-19; `kvasir_bench.py ub` = 0 on both):

```
boot guard: fresh, 0 failed run(s) in a row (last: none), limit 2 (boot 1, 0 failure(s) in all)
AFTER|STEP|1
boot guard: failure, 1 failed run(s) in a row (last: panic), limit 2 (boot 2, 1 failure(s) in all)
the run before this one ended in a panic: register wait timed out, PC=0x..., detail 1073872904, at ... us (Pico: 1073790984)
AFTER|CHECK|wait: the first timeout returned, the second in a row panicked (timeout, RESET_DONE)|ok
AFTER|STEP|2
SOFT_CHECK(depth < 8U) failed: first of two
SOFT_CHECK(depth < 4U) failed: second of two
boot guard: failure, 2 failed run(s) in a row (last: panic), limit 2: the policy runs (boot 3, 2 failure(s) in all)
the run before this one ended in a panic: check failed, PC=0x..., detail 0, at ... us
AFTER|CHECK|soft check: the first failure false, the second panicked|ok
AFTER|CHECK|the guard: the first boot at its limit (2 failed runs) went on|ok
AFTER|STEP|3
health: check 'loop' silent 110 ms (allowed 100 ms): starvation 1 of 2, still feeding
health: check 'loop' silent 110 ms (allowed 100 ms): starvation 2 of 2, panic
(a boot that panics in the guard before main: bootLoop, 3 failed runs)
boot guard: fresh, 0 failed run(s) in a row (last: none), limit 2 (boot 1, 0 failure(s) in all)
the run before this one ended in a panic: health check starved, PC=0x00000000, detail 0, at ... us (2 since the last report)
AFTER|CHECK|health: the first starvation fed, the second panicked (healthCheck, check 0)|ok
AFTER|CHECK|the guard: the second boot at its limit panicked (bootLoop, 3 failed runs)|ok
AFTER|STEP|5
boot guard: failure, 1 failed run(s) in a row (last: fault), limit 2 (boot 2, 1 failure(s) in all)
the run before this one ended in a fault on core 0 (1 since the last report, this is the first): CFSR 0x... HFSR ...
  PC=0x... LR=0x... SP=0x... xPSR=0x... EXC_RETURN=0x... ...
  R4=0x... ... MSP=0x... PSP=0x... ...
  type(...Fault) forced(...) info(...) address(...)          (RP2350 only)
AFTER|CHECK|fault: onFault called once (after the record)|ok
AFTER|DONE|ok=6|fail=0
```
