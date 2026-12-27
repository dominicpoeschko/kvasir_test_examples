# 169_isr_profiler_core1

The ISR profiler (`Kvasir_SDK/src/kvasir/StartUp/IsrProfiler.hpp`) on both cores of the RP2350. Each core runs its
own SysTick on the core clock - core 0 at 1 kHz, core 1 at 2 kHz - and lists `Kvasir::Startup::IsrProfiling` for that
vector in its own Startup list. After two seconds core 0 reads both cores' profiles and judges them:
`PROFILE|DONE|ok=..|fail=..`. RP2350 only: the RP2040's Cortex-M0+ has no DWT cycle counter.

## What it shows

- **`Kvasir::Startup::IsrProfiling<Policy>` in a SecondaryCore's list**: core 1's vector table gets the
  `IsrProfileWrapper`, exactly as core 0's does with the entry in the primary list. Each Cortex-M33 has its own DWT
  (it sits in the core's private peripheral bus), so core 1 starts its own cycle counter: the entry's
  `preEnableRuntimeInit` runs on core 1, before core 1's interrupts are enabled.
- **One record per core**: SysTick is exception -1 on both cores; the statistics are keyed by vector index, time
  source and core (`IsrProfileStats<Index, TimeSource, Core>`), so the two counts stay apart - core 1's is twice
  core 0's.
- **`isrProfiles<Startup>()` and `isrProfiles<Core1>()`**: either core's profiles, read here from core 0 (the
  statistics are atomics).
- The intervals are core cycles: SysTick's reload + 1 (150 000 at 1 kHz, 75 000 at 2 kHz on the 150 MHz clock).

## Wiring

None.

## Expected log

```
boot: test_examples(...) reset cause: ...
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
169_isr_profiler_core1: SysTick profiled on both cores, core 0 at 1000 Hz, core 1 at 2000 Hz, 150000000 Hz core clock
PROFILE|ROW|core 0|irq -1|... calls|every ... / 150000 / ... cycles|inside ... / ... / ... cycles
PROFILE|ROW|core 1|irq -1|... calls|every ... / 75000 / ... cycles|inside ... / ... / ... cycles
PROFILE|WINDOW|core 0 2000 calls|core 1 4000 calls|in 2s
PROFILE|CHECK|both rows are SysTick|ok
PROFILE|CHECK|core 0's record counts core 0's ticks|ok
PROFILE|CHECK|core 1's record counts core 1's ticks, apart from core 0's|ok
PROFILE|CHECK|core 0's interval is its reload|ok
PROFILE|CHECK|core 1's counter runs: its interval is its reload|ok
PROFILE|CHECK|core 1's durations are read|ok
PROFILE|DONE|ok=6|fail=0
```

Run 2026-10-20 on the Feather (`169_isr_profiler_core1_sanitize`): `ok=6|fail=0` after a flash and after each of three
`kvasir_bench.py reset`s, `ub` = 0; core 0 `every 149634 / 149999 / 150113 cycles|inside 32 / 34 / 479`, core 1
`every 74663 / 74999 / 75155|inside 27 / 31 / 482`. Before the profiler dropped samples across a stopped counter, every
run after a reset failed "core 0's interval is its reload" (the probe's session clears core 0's DEMCR.TRCENA for
~70 ms; core 1's DWT is not touched).

Through a Kvasir probe (Pico 2 W, 2026-12-06): `ok=6|fail=0` after a flash, a `reset` and a `reset --line`; the probe
leaves the DEMCR.TRCENA the firmware set (it clears only a TRCENA it set itself, and only with the DWT and ITM idle).
