# 78_isr_profiler

The SDK's ISR profiler on two TIMER0 alarms: a light 1 ms tick and a 10 ms interrupt whose
work grows and shrinks. The profiler times every entry of both with the DWT cycle counter,
and once a second the loop logs how often each ran and how long it took. RP2350 only: the
RP2040's Cortex-M0+ has no DWT cycle counter.

## What it shows

- **`Kvasir::Startup::IsrProfiling<Policy>`** (`kvasir/StartUp/IsrProfiler.hpp`): one more
  entry at the end of the example's ordinary Startup list. The vectors the policy picks go
  into the table as `IsrProfileWrapper`, which reads `DWT_CYCCNT`, calls the original handler
  and reads it again; the handlers know nothing of it. The entry turns the cycle counter on in
  its `preEnableRuntimeInit`, before the NVIC is enabled, so before any interrupt can fire.
- **`ProfileIndicesPolicy<TickAlarm::Irq{}, WorkAlarm::Irq{}>`**: only these two lines are
  wrapped, named through the drivers rather than typed as numbers. `ProfileAllPolicy` and
  `ProfileAllExceptPolicy<...>` (every vector but the listed ones: 143_isr_profiler_except) are
  the other choices.
- **`Kvasir::Startup::isrProfiles<Startup>()`**: one `IsrProfileSnapshot` per wrapped interrupt, with its call count,
  the interval between entries and the time inside the handler, each as min / average /
  max. The numbers are core cycles; the example puts them back into a `std::chrono`
  duration of the core clock (`Cycles`, `1 / HW::clockSpeedValue` s), so they print with a unit.
- The figures are **since boot**: the statistics are never reset. The work interrupt's
  loop runs 0..199 steps, one more on each call, so its min, average and max come apart
  while the tick's stay close together.

The list's checks apply as to any list (the entry adds no resource, ISR or contract of its own; the
checks read the list before the wrapping). 23_timer_alarm is the same list without the profiler.

## Wiring

None.

## Expected log

```
boot: test_examples(...) reset cause: ...
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
78_isr_profiler: alarm 0 every 1ms, alarm 1 every 10ms with 0..199 loop steps; profiled interrupts 0 and 1, core clock 150000000 Hz
irq 0: 1000 calls, every 999us / 1000us / 1000us, inside ...ns / ...ns / ...ns (min / avg / max)
irq 1: 100 calls, every 9999us / 10000us / 10000us, inside ...ns / ...ns / ...ns (min / avg / max)
```

The durations inside the handlers are not given here: nothing has run on hardware yet.
