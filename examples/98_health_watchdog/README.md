# 98_health_watchdog

A health-gated watchdog (`Kvasir_SDK/src/kvasir/Health/Health.hpp`): two checks - `blink` from a main-loop `turn()`,
`tick` from a 10 ms TIMER alarm interrupt - and a supervisor that feeds the watchdog only while both check in. A
tour across boots: each boot silences one check and the next boot names it from the starvation record; the last
step hangs the main loop, which the watchdog catches with no record. It judges itself: `HEALTH|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::Health::Check<C>` in an entry's `Extends`** (here `Blink`'s) and **`Health::checkIn<C>()`** where
  the progress is: one load and one store, from an interrupt too.
- **`Kvasir::Health::Supervisor<Startup, Watchdog, Clock, Config>`**: the checks found in the Startup list at
  compile time (`Startup::ExtendsOn<Hook::HealthCheck>`), `service()` each turn, the watchdog fed only while every
  check is inside its window (`maxInterval`; the first window `graceAfterBoot` longer); `Hook::AllChecksReported`
  once.
- **The watchdog's `gatedFeed`**: only the supervisor holds the key (`Health/HealthKey.hpp`); a plain
  `Watchdog::feed()`, `arm()` or `disarm()` does not compile - `arm()` reloads the counter and `disarm()` stops it,
  so each would be a way round. The supervisor owns the watchdog's life: its first `service()` arms it (not the
  Startup list - before that nothing feeds it), and `Health::holdOff()` first thing in `main` stops one the last run
  left armed (a watchdog reset leaves the RP2350's watchdog enabled). After the first `service()` `holdOff()` does
  nothing.
- **The default `StopFeeding` policy**: the starved check named in the log and in a CRC-checked `.noInit` record
  (`Kvasir::Health::lastStarvation`, "KHLT"), the coming reset announced to the printer, then the watchdog bites;
  `Supervisor::takeLastStarvation()` / `logReport()` at the next boot. `RaisePanic` and `LogOnly` are the others.
- **The statistics**: each check's longest silence (`Supervisor::worstMs(i)`).

## Wiring

None.

## Expected log

Feather RP2350 and Pico, `98_health_watchdog_sanitize` (2026-10-04; `kvasir_bench.py ub` = 0 on both):

```
HEALTH|CHECK|healthy second: both checks within their windows|ok
HEALTH|STEP|silencing blink
health: check 'blink' silent 310 ms (allowed 300 ms): watchdog reset follows
boot: ... reset cause: watchdog_timer
HEALTH|RECORD|check #0 'blink'|silent 310 ms|allowed 300 ms
HEALTH|CHECK|silenced blink: named, silent just over 300 ms|ok
HEALTH|STEP|silencing tick
health: check 'tick' silent 60 ms (allowed 50 ms): watchdog reset follows
HEALTH|RECORD|check #1 'tick'|silent 60 ms|allowed 50 ms
HEALTH|CHECK|silenced tick (an interrupt's check): named, silent just over 50 ms|ok
HEALTH|STEP|hanging the main loop
HEALTH|CHECK|main loop hung: the watchdog bit, no starvation record (nobody judged)|ok
HEALTH|DONE|ok=7|fail=0
```

## Running a tour like this one

Every reset the tour makes is announced to the log printer (the policy does it for a starvation, `main` for the
hang), and every tour boot waits for the printer to listen again before the next step: on the RP2040 a probe access
while the chip reboots parks core 0 in the boot ROM. Without the wait the next announcement fell into the printer's
reconnect and the Pico parked.
