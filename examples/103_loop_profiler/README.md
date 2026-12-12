# 103_loop_profiler

What each main-loop entry costs: `Kvasir::Profile::HookProfiler` (`Kvasir_SDK/src/kvasir/Runtime/LoopProfiler.hpp`),
injected into every `Startup::run<Hook>()`. Three local drivers and the SDK's `StackProtector` are on
`Hook::MainLoop`; after 3 s the device judges the numbers and `LoopReport` logs the table:
`LOOPPROF|DONE|ok=..|fail=..`.

## What it shows

- **The late hook `Kvasir::Startup::HookProfiler<Kvasir::Tag::User>`** (`Port/Extends.hpp`; `using type =
  Prof;`): one specialisation in the header every translation unit includes profiles every
  `run<Hook>()` / `runTurn<Hook>()` call. Not specialised, every call is
  the plain call it was (release images byte-identical, checked on 01, 82, 98, samd21_bench, water_mix, i2c_testing,
  rp2350_template).
- **`EntryStats` per entry**: count, average, worst, busy turns (`runTurn`: the entries that keep a sleeping loop
  awake); **`LoopStats`**: turns, period, slips over `turnBudget`, hook busy share.
- **The time source per core**: `DwtCyclesAt<Hz>` (DWT_CYCCNT, listed in the Startup list to switch it on) on the
  RP2350's M33, `SystickCycles<HW::SystickClock>` on the RP2040's M0+ (Armv6-M has no cycle counter). What one
  measurement costs is calibrated and subtracted: 1 cycle with DWT, 145 cycles with SysTick (~1.2 µs at 125 MHz).
- **Entry names from the functions**: `Fixed::turn`, template arguments dropped (`Kvasir::Profile::entryName<&fn>`,
  a firmware may specialise it).
- **`LoopReport<LoopProfile, Period>`**: a Startup-list entry that logs and clears every period.

## Wiring

None.

## Expected log

Feather RP2350, `103_loop_profiler_sanitize` (2026-10-04; `kvasir_bench.py ub` = 0):

```
loop profiler: time source DWT_CYCCNT (150000000 Hz), overhead 1 ticks per measurement, subtracted
LOOPPROF|overhead 1 ticks|turns 110541|Empty avg 93ns worst 1993ns|Fixed avg 20026ns|Spiky worst 3000913ns|slips 5
LOOPPROF|CHECK|every entry ran once a turn|ok
LOOPPROF|CHECK|an empty entry costs under 1 us after the overhead is subtracted|ok
LOOPPROF|CHECK|Fixed's 20 us is measured as such|ok
LOOPPROF|CHECK|Spiky's 3 ms is its worst|ok
LOOPPROF|CHECK|one slip per spike, over the 1 ms budget|ok
LOOPPROF|CHECK|entry names from the functions|ok
loop: 110541 turns, period avg 27µs worst 3027µs, 5 slip(s), hook busy 97.7%
loop:   LoopReport::turn 110541 runs avg 0µs worst 54µs busy 0
loop:   Spiky::turn 110541 runs avg 0µs worst 3000µs busy 0
loop:   Fixed::turn 110541 runs avg 20µs worst 24µs busy 0
loop:   Empty::turn 110541 runs avg 0µs worst 1µs busy 0
loop:   StackProtector::turn 110541 runs avg 2µs worst 9µs busy 0
LOOPPROF|DONE|ok=6|fail=0
```

Pico (RP2040, SysTick): overhead 145 ticks, 64 868 turns, Empty avg 144 ns, Fixed avg 20.3 µs, Spiky worst 3.0 ms,
5 slips, `ok=6|fail=0`, 0 UB.

## Run it

```
B=test_examples/build T=103_loop_profiler_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'LOOPPROF\|DONE'
```
