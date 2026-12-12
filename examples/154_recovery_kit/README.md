# 154_recovery_kit

The SDK's recovery primitives, the pieces a driver uses to keep trying on its own:

- `Kvasir::Backoff` (`Util/Backoff.hpp`) holds a pause that doubles after every failure.
- `Kvasir::LinkTracker` and `Kvasir::FailureStreak` (`Util/Link.hpp`) give a part's link state from its failures in a
  row.
- `Kvasir::FaultLog` (`Log/FaultLog.hpp`) combines a fault enum, a log limiter and a count per kind.
- `KVASIR_LOG_LIMITED` (`Log/LogLimited.hpp`) writes a limited log line.
- `Kvasir::Result` and `Kvasir::discard` (`Util/Result.hpp`) carry a value or the reason it failed.
- kvasir_devices' `Bus::Outcome` has fixed values, the results of every queued I2C bus.

Every step runs on made-up time points, so every run and every board logs the same lines. The example judges itself:
`RECOVERY|DONE|ok=..|fail=..`.

## What it shows

- **`Backoff<Clock, Cfg>`** waits 100, 200, 400, 800, 800 ms after five failures (`first` 100 ms, `longest` 800 ms).
  `due(now)` is false until the pause is over, then true. `succeeded()` goes back to the first pause.
  `doubledUpTo(d, longest)` is the doubling step on its own, and `Kvasir::Retry` uses it as well.
- **`LinkTracker<3>`** goes from `starting` to `answering` (bring-up 1). It stays `answering` through two failures,
  becomes `absent` on the third, and is `answering` again after a success (bring-up 2). It is the stored link that
  NorFlash keeps.
- **`FailureStreak<3>`** is the bare saturating streak. A driver uses it when it derives its link from its own state
  (`streak.link(up)`). `justAbsent()` is true exactly once per streak, for the one log line, which is how Ltc2400
  uses it.
- **`FaultLog<Clock, Fault, {}, 2>`** counts two kinds. `note(kind, now, key...)` counts the occurrence and asks the
  limiter whether the line goes out. One kind is noted 1000 times over 4 s. `count()` says 1000, and three lines get
  through (at 0, 1 and 3 s). Each later line ends in `(+N not logged)`, the occurrences dropped before it
  (`KVASIR_LOG_LIMITED`). Without logging, the limiter is an empty `NoRateLimiter` (`LogRateLimiter`), but the counts
  stay.
- **`Result<T, E>`** is `std::expected`: a value or the reason. `Kvasir::discard(r)` drops a `[[nodiscard]]` result
  on purpose.
- **`Bus::Outcome`** has the values `failed` 0, `nack` 1 and `ok` 2: what every queued I2C bus (RP and SAM) hands a
  request's callback (`Bus::TrackedOutcome` adds `cancelled` and `timedOut` on a bus that tracks requests).

## Wiring

None.

## Expected log

From `154_recovery_kit_sanitize` (2026-10-18; `kvasir_bench.py ub` = 0). The Feather RP2350 and the Pico (RP2040) log
the same lines:

```
154_recovery_kit: Backoff, LinkTracker, FailureStreak, FaultLog, LogLimited, Result, Bus::Outcome
RECOVERY|backoff: failure 1, next try in 100 ms
RECOVERY|backoff: failure 2, next try in 200 ms
RECOVERY|backoff: failure 3, next try in 400 ms
RECOVERY|backoff: failure 4, next try in 800 ms
RECOVERY|backoff: failure 5, next try in 800 ms
RECOVERY|CHECK|backoff doubles up to its ceiling, due once the pause is over|ok
RECOVERY|CHECK|a success starts it over|ok
RECOVERY|link: after 3 failures absent, bring-ups 1
RECOVERY|link: after a success answering, bring-ups 2
RECOVERY|CHECK|LinkTracker<3>: answering until the third failure, a bring-up counted per return|ok
RECOVERY|CHECK|FailureStreak<3>: justAbsent once per streak|ok
RECOVERY|fault: timeout at 0x48, occurrence 1
RECOVERY|fault: timeout at 0x48, occurrence 251 (+249 not logged)
RECOVERY|fault: timeout at 0x48, occurrence 751 (+499 not logged)
RECOVERY|fault: timeout counted 1000, overrun counted 0, lines logged 3
RECOVERY|CHECK|FaultLog: every occurrence counted, a handful logged|ok
RECOVERY|CHECK|Result: a value or the reason|ok
RECOVERY|CHECK|Bus::Outcome: failed 0, nack 1, ok 2|ok
RECOVERY|DONE|ok=7|fail=0
```

## Run it

```
B=test_examples/build T=154_recovery_kit_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 20 $B $T 'RECOVERY\|DONE'
python3 Kvasir_SDK/tools/kvasir_bench.py ub $B $T
```
