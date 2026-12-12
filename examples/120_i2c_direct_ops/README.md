# 120_i2c_direct_ops

The two ways a kvasir_devices I2C `Device` that is driven on its own (`device.turn()`, not a Bus or a
DeviceSet) reaches the engine, on a real part: the TCA9548A switch on the Feather's STEMMA bus (0x71 on the
bench; set `At` for another). The same scenario runs once through the chip's table - the default - and once on a
port with `EngineFeatures::directOps`, and both must do the same. It judges itself: `DIRECT|DONE|ok=..|fail=..`,
and leaves every channel of the switch closed.

## What it shows

- **The default, `directOps = false`**: `Device::turn()` calls the engine with its chip's
  `static constexpr EngineOps` table - one engine per port, whatever the chip types. On a firmware with eleven
  chip types that was ~32 KB less than one engine per chip type, and even with one chip type the table was not
  bigger (six single-chip examples, release: 28 to 104 B smaller).
- **`Kvasir::Engine::WithFeatures<I2c, F>` with `F.directOps = true`**: the same bus driver, whose devices call their
  chip's hooks directly, as a device set of one. This image has both: one engine through `Ops` (the table) and
  one through `SetOps` (the set of one) - `llvm-nm -C <elf> | grep -c 'Engine<.*startStep<.*detail::Ops<'` is 1.
- **The same device to the application either way**: bring-up, a write group with an Initial and a read-back
  (`Tca9548a::Channels`: written, read back 1 ms later and every 500 ms), an on-demand read
  (`request<Selected>()`), `restart()` replaying what the application set (0x5A, not the Initial 0), the periodic
  read-back finding no mismatch. The two runs end with the same counts.
- **An idle `turn()`**: 95 / 93 cycles (table / direct) in release_log, 179 / 179 in sanitize.
- **`120_i2c_direct_ops_lean`: the queued master's optional parts off** (the same source with
  `I2C_DIRECT_OPS_LEAN`; its bus config sets `queueFeatures{.latency = false, .counters = false,
  .timeoutSnapshot = false}`, `Kvasir::Bus::QueueFeatures` in kvasir_devices `BusTypes.hpp`, one struct for the I2C
  and the SPI master since 2026-10-25). The same scenario and the same results: the bus still moves requests, times
  a lost one out, recovers its lines and watches for a dead bus (`consecutiveFailures()` stays). Gone: the clock read
  in every interrupt entry (`takeLatency()`), `timeouts()` / `transfers()` / `sdaLowAfterAbort()` /
  `drainedRequests()` / `resuscitations()`, and the timeout snapshot (`lastTimeout()` / `logLastTimeout()`) - their
  accessors do not compile (a `static_assert` in main.cpp). What it saves, 2026-10-25 (clang, built from the same
  tree; re-taken after the timeout snapshot became a static of its own, LG3 P6 - before, its unread fields stayed
  in the default image and made the Pico's saving look like -1 496 B):

  | image | `.text` | `.bss` |
  |---|---|---|
  | Feather RP2350 release | 17 948 -> 17 716 (-232) | 476 -> 428 (-48) |
  | Feather RP2350 release_log | 28 396 -> 28 180 (-216) | 540 -> 492 (-48) |
  | Pico RP2040 release | 17 204 -> 16 976 (-228) | 476 -> 428 (-48) |
  | Pico RP2040 release_log | 28 644 -> 28 420 (-224) | 540 -> 492 (-48) |

## Wiring

A TCA9548A on the board's I2C bus (Feather: STEMMA QT, GPIO2 SDA / GPIO3 SCL) at 0x71 - the i2c_testing bench's
switch (A0 closed). Without one: `up:false` and both runs fail alike.

## Expected log

Feather RP2350, 2026-10-08, sanitize (0 UB reports); the cycles also from release_log:

```
120_i2c_direct_ops: TCA9548A at 0x71 on I2C1 (every optional part on), through its table, then with directOps
DIRECT|TABLE|up:true|masks read back 3/3|restart replayed 0x5A:true|6 writes|0 mismatches|idle turn 179 cycles|ok
DIRECT|DIRECT|up:true|masks read back 3/3|restart replayed 0x5A:true|6 writes|0 mismatches|idle turn 179 cycles|ok
DIRECT|SAME|both kinds did the same|ok
DIRECT|DONE|ok=3|fail=0
```

`120_i2c_direct_ops_lean`: the same lines, its banner ending `(latency, counters and timeout snapshot off)` (the
plain image's says `(every optional part on)`). Run on F 2026-10-25 (sanitize): those lines, `idle turn 179 cycles`,
`ok=3|fail=0`, 0 UB.

Pico (RP2040), `120_i2c_direct_ops_lean_sanitize`, 2026-10-25: the Pico has no switch on its bus (and no pull-ups),
so both runs say `up:false|masks read back 0/3|...|MISMATCH` (idle turn ~630 cycles), `DIRECT|SAME|... ok`,
`DIRECT|DONE|ok=1|fail=2`, 0 UB - the "without one" case of Wiring.
