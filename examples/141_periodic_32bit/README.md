# 141_periodic_32bit

The 8-byte timers of `Kvasir_SDK/src/kvasir/Util/Periodic.hpp` and a period changed at run time. An `Every` and an
`Every32` each fire at 100 ms, switch to 40 ms right after a firing and to 150 ms in the middle of a period; a
`Deadline32` is armed, read, fired once, restarted, read past its end and stopped. Every gap is measured on the core
clock (SysTick, 64 bits). It judges itself: `PERIODIC|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::Every32<Clock>` and `Kvasir::Deadline32<Clock>` are 8 bytes** (`static_assert`; `Every<Clock>` is 16):
  the last grid point / start and the period / interval as 32-bit counts of the clock's `ShortTick` (2^7 core cycles
  here: 0.853 us at 150 MHz, 1.024 us at 125 MHz), for structs kept in many copies.
- **`Every::setPeriod` and `Every32::setPeriod` count from the last grid point**: a shorter period fires that period
  after the last `due()` (40 ms, not 100), a longer one switched 25 ms into a period fires 150 ms after the last
  `due()` - never early - and the grid goes on at the new period. Each gap is checked within -2 us / +200 us (the
  loop polls; the 32-bit forms round a period to a whole ShortTick).
- **`Deadline32`**: stopped by default (`remaining()` 0), `restart()`, `armed()` / `expired()`, `remaining()` signed
  (20 ms left 10 ms into 30 ms, -5 ms 5 ms past the end), `due()` true exactly once and stopped after it, `stop()`.
- **Not on the board**: the wrap after 2^32 ShortTicks (about 61 min at 150 MHz, 73 min at 125 MHz). The SDK host test
  `Kvasir_SDK/tests/util_periodic_tests.cpp` drives it on a fake clock.
- The first `due()` of an `Every` is at its construction (the clock read in the constructor), so the example measures
  from the second firing on.

## Wiring

None.

## Expected log

Feather RP2350 and Pico, `141_periodic_32bit_sanitize` (2026-10-18; `kvasir_bench.py ub` = 0 on both). The Feather:

```
boot: test_examples(...) reset cause: por
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
141_periodic_32bit: Every / Every32 period switches and a Deadline32 on the core clock (150000000 Hz)
PERIODIC|CHECK|Every 100 ms|100000 us, wanted 100000 us|ok
PERIODIC|CHECK|Every shorter: 40 ms after the last due()|40000 us, wanted 40000 us|ok
PERIODIC|CHECK|Every longer, switched midway: 150 ms after the last due()|149999 us, wanted 150000 us|ok
PERIODIC|CHECK|Every then 150 ms|150000 us, wanted 150000 us|ok
PERIODIC|CHECK|Every32 100 ms|100000 us, wanted 100000 us|ok
PERIODIC|CHECK|Every32 shorter: 40 ms after the last due()|39999 us, wanted 40000 us|ok
PERIODIC|CHECK|Every32 longer, switched midway: 150 ms after the last due()|150000 us, wanted 150000 us|ok
PERIODIC|CHECK|Every32 then 150 ms|149999 us, wanted 150000 us|ok
PERIODIC|CHECK|Deadline32 starts stopped, remaining 0|0 us, wanted 0 us|ok
PERIODIC|CHECK|Deadline32 30 ms, 10 ms in: remaining|19999 us, wanted 20000 us|ok
PERIODIC|CHECK|Deadline32 armed, not expired|0 us, wanted 0 us|ok
PERIODIC|CHECK|Deadline32 due() at its end|29999 us, wanted 30000 us|ok
PERIODIC|CHECK|Deadline32 due() only once, then stopped|0 us, wanted 0 us|ok
PERIODIC|CHECK|Deadline32 5 ms past its end: remaining negative|-4999 us, wanted -5000 us|ok
PERIODIC|CHECK|Deadline32 stop(): stopped, remaining 0, never due|0 us, wanted 0 us|ok
PERIODIC|DONE|ok=15|fail=0
```

The Pico (125 MHz) gives the same lines within 2 us (`Every32 then 150 ms|149998 us`), `ok=15|fail=0`.
