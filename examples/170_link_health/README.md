# 170_link_health

A health check fed from a part's link (`Kvasir_SDK/src/kvasir/Health/LinkCheck.hpp`): the seam between a driver's own
recovery (Presence probing, its retry: rung 1-2) and the health supervisor (`onStarved`, the policy, the watchdog:
rung 4-5). Every part driver exports `Kvasir::Link link()` (`starting`, `answering`, `absent`, `offline`); a
`Health::LinkCheck<Part, C>` in the Startup list checks in on every main-loop turn the part answers, so the product
writes no check-in line - except for a part that is a local of `main`, which one `Health::checkInIf` line feeds.
Simulated parts whose `link()` the tour steers; a tour across one watchdog reset. It judges itself:
`LINK|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::Health::LinkCheck<Part, C>`**: a Startup entry - its `turn()` on `Hook::MainLoop` plus `Check<C>` -
  that checks in while `Part::link()` is `answering` or `offline`. `starting` and `absent` do not beat: a part that
  stays so longer than `maxInterval` (after `graceAfterBoot`) starves the check. `Part` needs
  `static Kvasir::Link link()`; anything else is a compile error that names the other forms.
- **`offline` beats**: a part not talked to on purpose (a bridge switched off) is neither a failure nor an absence,
  so it does not reset the board. `static constexpr bool offlineBeats = false;` in the check Config opts out.
- **The Config's own `onStarved`**: LinkCheck adds no recovery of its own. The radio's check restarts the part on
  rung 1; the part answers within the recovery window, `health: check 'radio' back after recovery 1`, no reset.
- **`LinkCheck<Health::Of<object>, C>`**: an object of static storage duration with a `link()` member (the sensor).
- **`Health::checkInIf<C>(x.link())`**, the hand-called form, for a part no entry can name: the bridge is a local of
  `main` (`Bridge bridge{};`), so the loop calls `checkInIf<BridgeCheck>(bridge.link())` once a turn, before
  `run<Hook::MainLoop>()`. `Check<C>` is no Startup entry itself: an entry's `Extends` lists it (`struct BridgeHealth {
  using Extends = brigand::list<Kvasir::Health::Check<BridgeCheck>>; };` - listed directly, Startup refuses it as "not
  a peripheral"). Its Config says `offlineBeats = false`: the bridge offline does not beat, the check starves after
  200 ms, and its `onStarved` only sets a request word - the part is main's, so main's loop serves it (restarts the
  part) on the next turn: the onStarved contract, start the recovery and never wait. Back within the recovery window,
  no starvation, the KHRV record names the bridge.
- **`Service<>`'s boot half**: its `runtimeInit` (before main, after `Boot::Report<>`) holds the watchdog off until
  the first turn and reports the run before's recoveries and starvation - main calls neither `Health::holdOff()` nor
  `Health::logReport()`. That report takes the starvation record, so the tour reads the copy `KeepStarvation` (an
  entry listed before `Service<>`) loaded first.
- **`Health::PolledCheck<&predicate, C>`**: a product predicate (`bool()`, here "every store written") as a check;
  false for half a window is no starvation.
- **A part absent for good**: the sensor's check starves after 200 ms, the default `StopFeeding` policy records it
  and lets the gated watchdog bite; the next boot reads the record ("sensor") and runs on healthy.

Every check but the bridge's is fed by an entry: `main` steers the simulation, feeds the bridge's check and runs
`Startup::run<Hook::MainLoop>()`.
The real parts whose `link()` a `LinkCheck` takes: the I2C `Device` (and `MonoPanel`, `TouchController`), the SPI chips,
`SdCard`, `Max31820`, `Display::DcsPanel`, `Display::Ssd1680`, the flash stores (`CellEeprom`, the SAM NVM stores:
`Kvasir::linkOf(retry)`), net's `W5500Raw`, `Tc6Raw`, `Cyw43Raw`. chip_rp_common's `PioQspi` has a `link()` too, but it
latches `absent` until its caller's `clearError()` (184 shows it): a check on it would turn one fault into a reset
loop - check the `DcsPanel` that retries it.

## Wiring

None.

## Expected log

Feather RP2350, `170_link_health_sanitize` (2026-10-21, the bridge step added; Pico the same, `kvasir_bench.py ub` = 0 on
both):
The `health: the run before this one ...` line(s) after the watchdog reset come from `Service<>`'s boot half; that
form of the run is still to be seen on a board.

```
boot: test_examples(...170_link_health_sanitize...) reset cause: core_reset
LINK|STEP|every part answering: three checks fed from their links, one checkInIf line in main
LINK|CHECK|healthy: every check within its window|ok
LINK|STEP|the sensor offline for 3 x maxInterval: offline beats
LINK|CHECK|offline is a beat: the sensor's check never starved|ok
LINK|STEP|the radio absent: its check's onStarved restarts it, it answers within the window
health: check 'radio' silent 210 ms (allowed 200 ms): recovery 1 of 1
health: check 'radio' back after recovery 1 (1 this run, 1 for this check)
LINK|CHECK|one restart from onStarved (rung 1)|ok
LINK|CHECK|no starvation: the supervisor fed on through the recovery|ok
LINK|CHECK|the recovery record: the radio, back after it|ok
LINK|STEP|the bridge (a local of main) offline: no beat for it, its onStarved asks the loop for a restart
health: check 'bridge' silent 210 ms (allowed 200 ms): recovery 1 of 1
health: check 'bridge' back after recovery 1 (2 this run, 1 for this check)
LINK|CHECK|checkInIf: offline is no beat with offlineBeats = false; one restart, asked by onStarved, run by the loop|ok
LINK|CHECK|no starvation: the bridge answered within its recovery window|ok
LINK|CHECK|the recovery record: the bridge, back after it|ok
LINK|STEP|the predicate false for half a window, then true again: not starved
LINK|CHECK|a predicate check: false briefly is not a starvation|ok
LINK|STEP|the sensor absent for good: starved by name, the watchdog resets
health: check 'sensor' silent 210 ms (allowed 200 ms): watchdog reset follows
boot: test_examples(...170_link_health_sanitize...) reset cause: watchdog_timer
health: the run before this one recovered 2 time(s) by onStarved, last check 'bridge' ... ms after boot
health: the run before this one starved check 'sensor' (#1): silent 210 ms, allowed 200 ms, ... ms after boot; checks past half their window 0x...
LINK|RECORD|check #1 'sensor'|silent 210 ms|allowed 200 ms
LINK|CHECK|the absent sensor: named by the record after the reset|ok
LINK|CHECK|healthy again after the reset, by itself|ok
LINK|DONE|ok=11|fail=0
```
