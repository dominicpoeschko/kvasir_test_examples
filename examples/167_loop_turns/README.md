# 167_loop_turns

The main-loop vocabulary of `Kvasir_SDK/src/kvasir/Port/Extends.hpp`: every component's loop step is `turn()`, the
health supervisor is a Startup entry (`Kvasir::Health::Service<>`), and a component the loop calls by hand is declared
(`Kvasir::Startup::DrivenByHand<...>`). The loop sleeps (`Kvasir::Executor`, as in 104): it wakes for the blink, for
the supervisor's next tick and for the executor's own timers. A tour across one watchdog reset: a healthy sleeping
run, then the blink's check falls silent and the supervisor - driven only from the hook - starves it; the next boot
names it from the starvation record and the run goes on healthy by itself. It judges itself:
`TURNS|DONE|ok=..|fail=..`.

## What it shows

- **`turn()` is the main-loop step**: static, no parameters, never blocks, returns `Kvasir::Turn`, `bool` or `void`.
  `Blink::turn()` returns `Turn::within(every.next() - now)`, so the sleeping loop wakes for it and not before. The
  SDK's, the chips' and the drivers' entries are all named so (the I2C/SPI masters, the flash stores, the boot guard,
  the image check, the task queue, LoopReport, the DCS panels); `handler(onEvent)` stays the name of event delivery
  (buttons, encoders).
- **`Kvasir::Health::Service<>` in the Startup list**: the supervisor's `turn()` (= `service()`, and the time to its
  next tick) runs from `Hook::MainLoop` - no hand `Health::service()` in the loop, and `Startup::runTurn` sees when
  the supervisor next needs the loop. Listed last: after the entries whose checks it judges.
- **The binding line** right after the supervisor's alias:

  ```cpp
  using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;
  template<>
  struct Kvasir::Health::SupervisorFor<Kvasir::Tag::User> { using type = ::Health; };
  ```

  It exists because a supervisor names its Startup (it finds the checks in the lists), so the list cannot name the
  supervisor: it lists `Service<>`, and the late hook (`kvasir/Port/Hooks.hpp`'s form) names the supervisor. Write
  `::Health`: inside the specialisation a plain `Health` finds the namespace `Kvasir::Health`. Without the line the
  build stops with "Health::Service<> without `template<> struct Kvasir::Health::SupervisorFor<Kvasir::Tag::User>
  ...`".
- **`Kvasir::Startup::DrivenByHand<HandLed>`**: `HandLed::turn()` is called by hand in the loop and is declared so. Had
  `HandLed` also an `Extends` on `Hook::MainLoop` (a driver that gains one), `runTurn<Hook::MainLoop>()` would not
  compile:

  ```
  static assertion failed due to requirement 'check': Startup entry HandLed is declared in
  Startup::DrivenByHand<...> and also driven by the hook Kvasir::Hook::MainLoop (its Extends): it runs twice a
  turn - drop the hand call and the declaration, or the Extends
  ```

  (the host test `kvasir_test_hooks_must_fail` holds that case). Opt-in: a hand call that is not declared stays legal
  (a nested wait loop that turns a bus once more).
- **The starvation judged from the hook**: with the blink's check silent, `Service<>` starves it after its 300 ms
  window, the default `StopFeeding` policy records it, announces the reset and lets the watchdog bite; the next boot
  reads the record and goes on.
- **`Service<>`'s boot half**: its `runtimeInit` (before main, after `Boot::Report<>` - the list rule
  HealthServiceAfterReport refuses the other order) holds the watchdog off until the first turn arms it (a watchdog
  reset leaves the RP2350's enabled) and prints the line naming the check the run before starved: main calls neither
  `Health::holdOff()` nor `Health::logReport()`. That report takes the record, so the tour's own copy comes from
  `KeepStarvation`, an entry listed before `Service<>` whose `runtimeInit` loads it first.

## Wiring

None.

## Expected log

Feather RP2350, `167_loop_turns_sanitize` (2026-10-19; `kvasir_bench.py ub` = 0). The
`health: the run before this one ...` line after the watchdog reset comes from `Service<>`'s boot half, before main's
first line (seen so on the Feather and the Pico, 2026-10-24, `ub` = 0 on both).

```
boot: test_examples(...167_loop_turns_sanitize...) reset cause: run_low
TURNS|STEP|a healthy sleeping loop, the supervisor driven from the hook
TURNS|RUN|blinks 22|ticks 200|hand turns 877|slept 91.7%|worst silence blink 90 ms tick 0 ms
TURNS|CHECK|healthy: both checks within their windows, judged by Service<> alone|ok
TURNS|CHECK|Blink's Turn::within woke the loop every 100 ms|ok
TURNS|CHECK|the hand-driven component ran (declared, not listed with an Extends)|ok
TURNS|CHECK|the loop sleeps most of the time: every entry says when it needs the loop|ok
TURNS|STEP|silencing blink: the supervisor starves it from the hook, the watchdog resets
health: check 'blink' silent 310 ms (allowed 300 ms): watchdog reset follows
boot: test_examples(...167_loop_turns_sanitize...) reset cause: watchdog_timer
health: the run before this one starved check 'blink' (#0): silent 310 ms, allowed 300 ms, ... ms after boot; checks past half their window 0x...
TURNS|RECORD|check #0 'blink'|silent 310 ms|allowed 300 ms
TURNS|CHECK|the silenced blink: named by the record, silent just over 300 ms|ok
TURNS|CHECK|healthy again after the reset, by itself|ok
TURNS|DONE|ok=6|fail=0
```

The loop slept 91.7 % of the healthy two seconds: it wakes for the blink (100 ms), the supervisor's tick (10 ms), the
executor's report and the tick alarm's interrupt; "hand turns" counts the loop's turns.
