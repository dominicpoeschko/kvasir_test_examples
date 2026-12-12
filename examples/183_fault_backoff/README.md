# 183_fault_backoff

The device engine's fault-backoff knobs (kvasir_devices `Engine/DeviceConfig.hpp` `EngineDefaults`: `faultBackoff`,
`faultBackoffLongest`, `faultBackoffResetOn`; the pause is `Engine/Engine.hpp` `faultPause`), measured on the board's
clock. Four I2C devices of one chip description (`ThreeStep`: three Init steps) on a bus the example simulates: its
parts ACK the first two steps of their bring-up and NAK the third, six times in a row, then answer. Each device's
Config changes one knob; the bus measures every pause between a NAKed third step and the next bring-up's first read.
One `BACKOFF|CHECK` line per device, then `BACKOFF|DONE|ok=..|fail=..` once all four are up; then they run on (a read
every 100 ms). Both RP chips.

## What it shows

- **`faultBackoff`** (default 5 ms): the first pause after a failed bring-up; a Config with `faultBackoff = 2ms`
  starts at 2 ms.
- **The doubling**: while the faults go on, each pause is twice the last. A part that ACKs the first steps of its
  bring-up and NAKs a later one keeps doubling: with `faultBackoffResetOn = BackoffReset::scriptCompleted` (the
  default) only a script that goes through starts it over.
- **`faultBackoffLongest`** (default 1 s): the ceiling the doubling stops at - 15 ms here: 5, 10, 15, 15, 15, 15 ms.
- **`faultBackoffResetOn = BackoffReset::anyAck`**: every ACK starts the pause over, so such a part is retried every
  `faultBackoff` - 5 ms each time.
- A Config redeclares only the knob it changes (`struct Ceiling15ms { static constexpr std::uint8_t address = 0x22;
  static constexpr auto faultBackoffLongest = 15ms; };`); the rest keep `EngineDefaults`
  (`faultBackoffLongest >= faultBackoff` is a `static_assert` in the Device).
- **Recovery by itself**: every device answers once its part stops NAKing - one bring-up, six errors - with no reset
  and no retry in the application.
- **The bus**: a queued I2C master's shape - `Kvasir::I2C::Queue::I2CRequest<16>` (address, register prefix, send and
  receive spans, a `StaticFunction` callback), `submit()` (false when full), `Kvasir::Bus::Outcome` - answered from the
  main loop by four part models instead of a peripheral. The engine cannot tell; the same way the host tests drive it
  (kvasir_devices `test/i2c/FakeBus.hpp`, engine_test's backoff cases).

## Wiring

None.

## Expected log

`183_fault_backoff_sanitize` on the Feather RP2350, 2026-10-21 (`kvasir_bench.py ub` = 0; the same after a reset):

```
183_fault_backoff: four parts NAK the third step of their bring-up 6 times, then answer
BACKOFF|defaults: 5 ms, doubling to 1 s|pauses (us) 5085 10050 20059 40036 80078 160049|wanted (ms) 5 10 20 40 80 160|1 bring-ups, 6 errors
BACKOFF|CHECK|defaults: 5 ms, doubling to 1 s|ok
BACKOFF|faultBackoff 2 ms|pauses (us) 2079 4042 8037 16059 32040 64082|wanted (ms) 2 4 8 16 32 64|1 bring-ups, 6 errors
BACKOFF|CHECK|faultBackoff 2 ms|ok
BACKOFF|faultBackoffLongest 15 ms|pauses (us) 5086 10053 15051 15051 15038 15037|wanted (ms) 5 10 15 15 15 15|1 bring-ups, 6 errors
BACKOFF|CHECK|faultBackoffLongest 15 ms|ok
BACKOFF|faultBackoffResetOn anyAck|pauses (us) 5088 5051 5041 5040 5032 5036|wanted (ms) 5 5 5 5 5 5|1 bring-ups, 6 errors
BACKOFF|CHECK|faultBackoffResetOn anyAck|ok
BACKOFF|DONE|ok=4|fail=0|up after 316ms
```

A pause is the knob's plus the main-loop turns that see the NAK and run the next step: under 100 us here; the check
allows 2 ms. "up after" is the defaults' device: 5 + 10 + 20 + 40 + 80 + 160 = 315 ms. The Pico (2026-10-21, ub 0): the same checks, `ok=4|fail=0|up after 317ms`, pauses 5167 10099 20116 40069 80074
160094 us (defaults) - within 170 us of the knob.
