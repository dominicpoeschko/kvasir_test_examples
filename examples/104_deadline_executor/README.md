# 104_deadline_executor

A main loop that sleeps: `Kvasir::Executor` (`Kvasir_SDK/src/kvasir/Runtime/Executor.hpp`). Several timed things share
TIMER0 alarm 3 through the executor; the loop runs `Startup::runTurn<Hook::MainLoop>()` and sleeps in WFE until the
earliest deadline or an interrupt. It judges itself after 3 s: `EXEC|DONE|ok=..|fail=..`.

## What it shows

- **Many timers on one comparator**: `Exec::Timer`, `Exec::in()`, `Exec::every()`; the callbacks run in the main
  loop (thread mode), the alarm's interrupt (`Kvasir::noWork`) only ends the sleep.
- **Periodic work declared in a type**: `Extend<Hook::Periodic<heartbeatPeriod>, &Heartbeat::tick>` with `constexpr
  auto heartbeatPeriod = 250ms;` - periods are std::chrono durations - linked by `Exec::adopt<Startup>()`, which
  also names, once at boot, the main-loop functions that return void and would keep the loop awake (none here).
- **`Repeat::catchUp` vs `Repeat::skip`** after a deliberate 40 ms stall of the loop at 1 s: catch-up runs every
  missed 10 ms period, skip runs once and counts the missed ones in `missed()`.
- **`Exec::post(Deferred)` from an interrupt** (alarm 0, every 7 ms): the work runs in the loop; posts that arrive
  while it is still pending coalesce into one run.
- **`Startup::runTurn` + `Exec::sleep`**: each main-loop function says when it next needs the loop (`Kvasir::Turn`;
  `StackProtector` says idle, the executor's own `turn()` the time to its next timer), so turns stay near wakes.
- **`ExecutorReport<Exec, reportPeriod>`**: once a second the callbacks, turns, wakes, worst lateness and sleep share.
- **SysTick counts while the core sleeps in WFE** on both RP chips: the two clocks across the run agree to a few µs.

## Wiring

None.

## Expected log

Feather RP2350, `104_deadline_executor_sanitize` (2026-10-04; `kvasir_bench.py ub` = 0):

```
104_deadline_executor: timers on TIMER0 alarm 3, heartbeat 250ms, 10ms catch-up and skip, ISR post every 7ms
executor: 347 callbacks, 506 turns, 504 wakes, worst lateness 58µs, slept 99.5%
executor: 341 callbacks, 489 turns, 488 wakes, worst lateness 30087µs, slept 95.6%      (the second with the stall)
executor: 348 callbacks, 510 turns, 510 wakes, worst lateness 45µs, slept 99.6%
EXEC|catchUp 301 skip 298 (missed 3) heartbeat 13 deferred 423/428 turns 1506 wakes 1502 slept 98.2%
EXEC|CLOCKS|timer 3000057µs|systick 3000057µs
EXEC|CHECK|catchUp ran every 10 ms period, the stall's too|ok
EXEC|CHECK|skip ran once after the stall and counted the missed periods|ok
EXEC|CHECK|Hook::Periodic<250ms> through adopt()|ok
EXEC|CHECK|the ISR's posts ran in the loop (coalesced only while it stalled)|ok
EXEC|CHECK|worst lateness outside the stall under 2 ms|ok
EXEC|CHECK|the loop sleeps; turns stay near wakes|ok
EXEC|DONE|ok=6|fail=0
```

Pico (RP2040), the same: `ok=6|fail=0`, slept 97.9 %, worst lateness outside the stall 148 µs, clocks 3000075 /
3000077 µs, 0 UB.

## Run it

```
B=test_examples/build T=104_deadline_executor_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'EXEC\|DONE'
```
