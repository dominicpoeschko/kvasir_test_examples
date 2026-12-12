# 161_reaction_call

The `Call<&fn>` reactions, each named through its component's late hook (the table of hooks is the header comment of
`Kvasir_SDK/src/kvasir/Port/Hooks.hpp`). Boot 1: a register wait that times out, a failed soft check and a health
check that stops checking in each call the application - the last one is followed by the watchdog's reset. Boot 2:
the boot guard (limit 1) counts that starved run as a failure and, at its limit, calls the application from its
`runtimeInit`, before `main`. A tour across that one reset: `CALL|DONE|ok=..|fail=..`.

## What it shows

- **`Register::WaitPolicy` = `OnTimeout::Call<&onTimeout>`**, before anything instantiates a chip wait:

  ```cpp
  template<>
  struct Kvasir::Register::WaitPolicy<Kvasir::Tag::User> {
      using type = Kvasir::Register::OnTimeout::Call<&onTimeout>;
  };
  ```

  Every wait that names no policy is bounded; a timeout calls `onTimeout(address)` (the polled register, 0 for a
  callable) and hands back the `WaitResult`. The chip StartUp holds SPI1 in reset, so `RESETS.RESET_DONE.spi1` never
  sets. The chip's own boot waits ran under it too, none timed out.
- **`Check::SoftFailureReaction` = `OnSoftFailure::Call<&onSoftFailure>`**: the soft check's error line, then
  `onSoftFailure()`, then false - also in the sanitize variant, whose default would panic.
- **`Health::StarvationReaction` = `OnStarvation::Call<&onStarved>`**: `onStarved(Starved const&)` gets the check's
  name, its silence and its window; it notes them in `.noInit` and announces the coming reset to the printer (as
  `StopFeeding` does). `KeepFeeding` is false (the default), so the watchdog resets the chip; `Call<&fn, true>`
  would keep feeding, as `OnStarvation::Log`.
- **`BootGuard::LimitReaction` = `OnLimit::Call<&onLimit>`**: `onLimit(Report const&)` gets the guard's verdict and
  state at the limit - here a failure, one failed run, the last one a starvation (a record an earlier image left on
  the board can make it two).

One hook form, `On<Event>::` reactions with one meaning each: Call = the application's function. Host test: `Kvasir_SDK/tests/reactions_call_tests.cpp`.

## Wiring

None.

The guard's count must start fresh: a power-on, or `kvasir_bench.py poke --stale-ok <B> <T>
'Kvasir::BootGuard::state$' 0` before the flash - another guard image run before it (97, 126, 144, 162-164) leaves its
record, and this one's first verdict then counts it.

## Expected log

Feather RP2350 and Pico, `161_reaction_call_sanitize` (2026-10-19; `kvasir_bench.py ub` = 0 on both):

```
boot guard: fresh, 0 failed run(s) in a row (last: none), limit 1 (boot 1, 0 failure(s) in all)
CALL|CHECK|a wait that times out: onTimeout(RESET_DONE), carries on|ok
CALL|CHECK|a wait that holds: no call|ok
SOFT_CHECK(depth < 8U) failed: depth 9 over 8
CALL|CHECK|a failed soft check: onSoftFailure once, false, the run goes on|ok
CALL|STEP|silencing the loop's check
CALL|STARVED|'loop'|silent 110 ms|allowed 100 ms
boot guard: failure, 1 failed run(s) in a row (last: health check starved), limit 1: the policy runs (boot 2, 1 failure(s) in all)
boot: ... reset cause: watchdog_timer
CALL|LIMIT|calls=1|verdict=failure|consecutive=1|last failure=health check starved
CALL|CHECK|boot 1's starved check: onStarved called once, silent just over 100 ms|ok
CALL|CHECK|the guard at its limit: onLimit called once with a starvation failure|ok
CALL|DONE|ok=5|fail=0
```
