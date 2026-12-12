# 143_isr_profiler_except

The ISR profiler (`Kvasir_SDK/src/kvasir/StartUp/IsrProfiler.hpp`) with an exclusion list: 78's two TIMER0 alarms - a
light 1 ms tick and a 10 ms one whose work grows and shrinks - under `ProfileAllExceptPolicy<TickAlarm::Irq{}>`, which
wraps every vector with a handler except the tick. After two seconds the example reads the profiles once and judges
them: `PROFILE|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::Startup::ProfileAllExceptPolicy<Irq...>`** in the list entry `Kvasir::Startup::IsrProfiling<Policy>`: every installed
  vector gets the cycle-counter wrapper except the ones listed - here the 1 ms tick, the hot path that should not pay
  for it. 78 shows the opposite list, `ProfileIndicesPolicy`.
- **`isrProfiles<Startup>()` then has a row per wrapped vector** (`isrProfiledCount<Startup>`, 7 here): the work alarm (irq 1), SysTick
  (exception -1) and the fault handlers' system exceptions (-13 .. -9); the tick's index (irq 0) has none, and the
  tick still runs (2000 calls in 2 s).
- **What the wider list costs**: 40 bytes of statistics in RAM per wrapped vector (`llvm-nm -S` of
  `143_isr_profiler_except_release.elf`: count, min/max interval and duration, the last entry, two 64-bit sums, a
  first-call flag), so 280 B here against 80 B for 78's two; `.text` 7012 B (78: 4356 B, a different main).
- DWT CYCCNT is the time source, which the RP2040's Cortex-M0+ does not have: RP2350 only, like 78.

## Wiring

None.

## Expected log

Feather RP2350, `143_isr_profiler_except_sanitize` (2026-10-20, after a `kvasir_bench.py reset`; `ub` = 0):

```
143_isr_profiler_except: every vector profiled except irq 0 (the 1ms tick); 7 wrapped
PROFILE|ROW|irq -1|17 calls|every 111846µs / 111848µs / 111849µs|inside 166ns / 260ns / 1813ns (min / avg / max)
PROFILE|ROW|irq 1|200 calls|every 9998µs / 9999µs / 10000µs|inside 1406ns / 6793ns / 11980ns (min / avg / max)
PROFILE|CHECK|more than one vector wrapped|ok
PROFILE|CHECK|the excluded tick has no row|ok
PROFILE|CHECK|the tick ran unprofiled|ok
PROFILE|CHECK|the work alarm's row counts its calls|ok
PROFILE|DONE|ok=4|fail=0|ticks=2000|work calls=200
```

No minimum of 0: the probe's session clears DEMCR.TRCENA for ~70 ms after a reset and the cycle counter stands
still then; the profiler starts it again and drops the samples across that stretch (one across it would read as
`every 0µs` / `inside 0ns` and pull the average down).
