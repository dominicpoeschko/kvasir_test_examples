# 131_health_deferred

A health supervisor serviced from a timer interrupt, its recoveries run by the main loop
(`Kvasir_SDK/src/kvasir/Health/Health.hpp`, the Supervisor Config's `deferRecoveries`). Because the interrupt keeps
judging while the main loop hangs, a hung loop is a starved check with a name, like any other. In
98_health_watchdog the supervisor runs in the loop, so a hang there leaves no record. A tour across four boots: each
boot sets something off, and the next boot judges what the records say. It judges itself:
`DEFER|DONE|ok=..|fail=..`.

## What it shows

- **`deferRecoveries = true`** in the Supervisor Config. `service()` runs in a 10 ms TIMER alarm interrupt and only
  **requests** a recovery ("recovery 1 of 2 requested"). `Supervisor::runRecoveries()`, in a main-loop entry, runs it
  in thread mode, as `onStarved`'s contract wants: the example reads IPSR inside `onStarved` and expects 0. The
  request stays pending in between (`pendingRecoveries()`). The window starts at the request, so the loop's delay
  counts against it.
- **A check on the main loop itself** (`loop`, one beat per turn, no `onStarved`). A hung loop starves it, and the
  interrupt's `StopFeeding` names it in the starvation record, announces the reset to the printer and lets the
  watchdog bite.
- **`Recovery::cannot`** from the loop's `onStarved` escalates at the next `service()`, not after the recovery window
  (220 ms after the wedge; the window is 300 ms). The record shows the silence that led to the request
  ("silent 220 ms (allowed 200 ms)"), as it would without `deferRecoveries`.
- **A hang inside `onStarved`**: the loop stops with it, `loop` starves, and the "KHRV" record names the rung that was
  running (`inProgress`: engine, attempt 1).
- What does not change: `worstToEscalationMs<C>()` (a `static_assert`, 1330 ms for `engine`). The
  `period x 2 + recoveryBudget < timeout` assert does not apply, because the interrupt feeds the watchdog and the
  loop's own check bounds `onStarved`.

## Wiring

None.

## Expected log

On the Feather RP2350 and the Pico (RP2040), `131_health_deferred_sanitize` under a printer: `ok=10|fail=0`,
`kvasir_bench.py ub` = 0. The lines that matter:

```
DEFER|CHECK|healthy second: every check within its window|ok
DEFER|STEP|0|wedging engine once
health: check 'engine' silent 210 ms (allowed 200 ms): recovery 1 of 2 requested
DEFER|CALL|engine|attempt 1 of 2
health: check 'engine' back after recovery 1 (1 this run, 1 for this check)
DEFER|CHECK|0|engine wedged once: rung 1 requested, run by the loop, recovered|ok
DEFER|CHECK|0|onStarved ran in thread mode (IPSR 0)|ok
DEFER|CHECK|0|the request was pending until the loop's next turn|ok
DEFER|STEP|0|engine wedged for good, its onStarved cannot
health: check 'engine' silent 210 ms (allowed 200 ms): recovery 1 of 2 requested
DEFER|CALL|engine|attempt 1 of 2
health: onStarved of 'engine' cannot recover
health: check 'engine' still silent after 1 recovery attempt(s): escalating
health: check 'engine' silent 220 ms (allowed 200 ms): watchdog reset follows
boot: ... reset cause: watchdog_timer
health: the run before this one recovered 1 time(s) by onStarved, last check 'engine' 1343 ms after boot
health: the run before this one escalated a check after 1 recovery attempt(s)
health: the run before this one starved check 'engine' (#0): silent 220 ms, allowed 200 ms, ...
DEFER|RECORD|cannot|escalated 220 ms after the wedge (bound 270 ms)|rungs 1
DEFER|CHECK|1|engine: Recovery::cannot escalated at the next service(), after 1 rung|ok
DEFER|STEP|1|hanging the main loop
health: check 'loop' silent 110 ms (allowed 100 ms): watchdog reset follows
health: the run before this one starved check 'loop' (#1): silent 110 ms, allowed 100 ms, ...
DEFER|CHECK|2|main loop hung: the interrupt named 'loop' in the starvation record|ok
DEFER|STEP|2|onStarved of engine hangs
health: check 'engine' silent 210 ms (allowed 200 ms): recovery 1 of 2 requested
DEFER|CALL|engine|attempt 1 of 2
health: check 'loop' silent 110 ms (allowed 100 ms): watchdog reset follows
health: the run before this one was reset while onStarved of 'engine' ran (attempt 1 of 2)
health: the run before this one starved check 'loop' (#1): silent 110 ms, allowed 100 ms, ...
DEFER|CHECK|3|hang inside onStarved: 'loop' starved, KHRV names engine's rung 1|ok
DEFER|DONE|ok=10|fail=0
```

The `StopFeeding` lines come from the interrupt. `beginFatal()` puts the log into its panic mode there, so they
reach the printer before the watchdog bites.
