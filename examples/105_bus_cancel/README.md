# 105_bus_cancel

Cancelling queued bus requests, and requests with a deadline: the queued SPI and I2C masters with tickets
and per-request deadlines (`queueFeatures{.cancel, .deadlines}` on both, `Kvasir::Bus::QueueFeatures`), types in
`kvasir_devices/src/kvasir/Devices/BusTypes.hpp`. The SPI header with nothing attached gives transfers long enough to
cancel on the wire; the I2C header gives probes to cancel in the queue. It judges itself: `CANCEL|DONE|ok=..|fail=..`.

## What it shows

- **`submitTracked()` -> `Kvasir::Bus::Ticket`, `cancel(ticket)` -> `removed` / `stopping` / `tooLate`.** Opt-in per
  bus (`SpiTiming::queueFeatures`, `I2cConfig::queueFeatures`: the same struct); without them a
  bus keeps its request and result types byte for byte (checked on i2c_testing and water_mix release images).
- **An SPI transfer cancelled on the wire**: SPI's abort is synchronous, so `removed`, the callback (`cancelled`)
  before `cancel()` returns, CS up, and the buffer untouched afterwards (filled with 0xA5 after the callback, still
  0xA5 200 ms later: the DMA really stopped).
- **A queued request cancelled before it starts**: a tombstone in the queue, its callback at once, never on the wire
  (the queue's `transfers()` counts 2 for A, B cancelled, C).
- **`Request::deadline`**: a request stuck behind a 131 ms transfer completes `timedOut` at its deadline (20 ms)
  without going out.
- **`abortable = false`** (dominic, 2026-10-04): a transfer on the wire that must not be cut (an SD block write)
  runs to its end; `cancel()` says `tooLate`.
- **I2C**: a queued probe cancelled before it starts; a read on the wire is `stopping` - ENABLE.ABORT issues a STOP
  after the current byte and TX_ABRT completes it `cancelled` from the interrupt, or a NAK that came first keeps its
  own result.
- **One queue core under both buses** (kvasir_devices `Bus/`, step 149 LG3): the same tickets, tombstones, deadlines,
  callback rule and dead-bus rule, and the same result type (`Bus::Outcome` / `Bus::TrackedOutcome`; SPI's `ok` was
  `succeeded`). `CANCEL|streak|...`: a cancel or a deadline cut leaves the dead-bus streak (`consecutiveFailures()`)
  where it was, a NAK resets it. `CANCEL|resubmit|i2c`: a request already past its deadline gets `timedOut`, and the
  probe its callback submits runs after the callback - one callback each.
- **Exactly one callback per accepted request**, whatever happened (14 for 14).

## Wiring

None. The Feather's I2C header is the i2c_testing bench chain, whose parts are unpowered under any other firmware: the
I2C reads here are NAKed. A cancel of a read a part answers needs i2c_testing's own image (not run yet).

## Expected log

Feather RP2350, `105_bus_cancel_sanitize` (2026-10-04; `kvasir_bench.py ub` = 0; the result numbers and the
`streak`/`resubmit` lines since 2026-10-25, step 149 LG3 - re-taken on F and P the same day, as below):

```
105_bus_cancel: SPI 250000 Hz with nothing attached, I2C 400 kHz, tickets and deadlines on both
CANCEL|spi in flight: cancel -> 1, result 3, rx untouched true             (1 = removed, 3 = cancelled)
CANCEL|spi queued: B 1 (callback at once true), A 2, C 2, 2 transfer(s) on the wire   (2 = ok)
CANCEL|spi deadline: D 4 after 20ms, 1 transfer(s) on the wire             (4 = timedOut)
CANCEL|streak|spi: 0 before the cancel, 0 after it and the deadline
CANCEL|spi not abortable: cancel -> 0, result 2                            (0 = tooLate, 2 = ok)
CANCEL|i2c queued: probe 4 1 (at once true), probes 1-3 1 1 1              (I2C: 1 = nack)
CANCEL|i2c in flight: cancel -> 2, result 1                                (stopping; the NAK came first)
CANCEL|streak|i2c: 0 before, 0 after (result 1)
CANCEL|resubmit|i2c: 2 callbacks for 2 requests, results 4 1               (timedOut, then the probe's NAK)
CANCEL|callbacks: 14 for 14 requests
CANCEL|DONE|ok=11|fail=0
```

Pico (RP2040): `ok=11|fail=0`, 0 UB. Its I2C header has no pull-ups: SDA reads low, the driver starts nothing and
recovers the "stuck" bus, which fails what was queued when it began, so the probes fail and the read is still queued
when it is cancelled (`removed`, `cancelled`); the resubmitted probe fails at the next recovery (`4 0`). Taken
2026-10-25: `probes 1-3 0 0 0`, `cancel -> 1, result 3`, `streak|i2c: 0 before, 0 after (result 3)`, `results 4 0`,
`14 for 14`, the SPI lines as on F.

## Run it

```
B=test_examples/build T=105_bus_cancel_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'CANCEL\|DONE'
```
