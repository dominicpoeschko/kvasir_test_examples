# 205_clock_checks_off

`Kvasir::Clocks::XoscStartupConfig` has two switches for what the RP clock init records and verifies. This image turns
both off. Both are on by default, and 204_clock_tree_checks shows them working:

- `recordCheck`: every crystal check keeps a `Clocks::CrystalCheck` record.
- `verifyClkSys`: clk_sys is counted against the crystal before the full clock's flash timing goes on and before a
  flash write.

With both off, neither is built:

- The crystal check still runs: XoscMeasured's counts.
- The ROSC's randomisation still goes off first. That is `roscRandomisationOff`, a switch of its own.
- The record accessors say none.
- The flash timing and the queries go by the registers.

An image that runs from flash may choose this to save the code. A flash timing that is wrong for the clock stops such an
image at once, so only an image that reads only data through XIP (a RAM image) needs the counts. Both chips.

## What it shows

- **The hook with both switches off**:

  ```cpp
  struct Lean : Kvasir::Clocks::XoscMeasured {
      static constexpr bool recordCheck  = false;
      static constexpr bool verifyClkSys = false;
  };
  template<> struct Kvasir::Clocks::XoscStartupConfig<Kvasir::Tag::User> { using type = Lean; };
  ```

- **The clock init** still finishes on the measured crystal (`initResult()` ok). clk_sys is at the full clock by the
  frequency counter.
- **No record**:
  - `lastInitCrystalCheck()`, `lastTryCrystalCheck()` and `DegradedBoot::Report`'s `bootCrystal` / `lastTryCrystal` are
    empty;
  - a run-time `crystalStarted()` works and records nothing;
  - the degraded boot's note has no crystal-check line.
- **No counts**: `onVerifiedFullClock()` and `xipTimingTrusted()` take the registers' word, and `Report::slowFlash`
  stays false. `peripheryClockInit()` and `flashAfterSwitchUp()` apply the full timing by the registers, as before the
  switch existed.
- **The ROSC's randomisation off** all the same (RP2350).

**What it saves**: 01_blink release with the defaults against both switches off:

| | RP2350 (Pico 2 tree) | RP2040 (Pico tree) |
|---|---|---|
| before the crystal-check record and the counts existed | 7616 B | 5808 B |
| both on (the default) | +1064 B code, +216 B RAM | +1120 B code, +216 B RAM |
| `recordCheck` off | +680 B | +752 B |
| `verifyClkSys` off | +464 B | +480 B |
| both off | +88 B, RAM unchanged | +80 B, RAM unchanged |

Both off leaves the range-aware clk_ref divisor and the randomisation switch. Measured 2026-11-04, clang release,
`llvm-size` text.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build_pico2; T=205_clock_checks_off_sanitize
python3 $K flash $B $T --jlink "<your J-Link>" && python3 $K wait-for $B $T --jlink "<your J-Link>" 'CLKOFF\|DONE'
for i in 1 2 3 4 5; do python3 $K reset $B $T --jlink "<your J-Link>" --line; python3 $K wait-for $B $T --jlink "<your J-Link>" 'CLKOFF\|DONE'; done
```

Ran on the Pico 2 + W5500 on 2026-11-04, clang sanitize: the flash boot and 5 RUN-pin boots `ok=9|fail=0`, ub 0. The
Pico tree builds it (8 checks, no randomisation on the RP2040); its run is owed.

## Expected log

```
CLKOFF|CHECK|the clock init finished: the crystal measured as before|ok
CLKOFF|CHECK|no record of the boot's check (lastInitCrystalCheck)|ok
CLKOFF|CHECK|none in DegradedBoot::Report either|ok
CLKOFF|CHECK|a run-time try works and records nothing|ok
CLKOFF|FREQ|clk_sys 150000 kHz
CLKOFF|CHECK|clk_sys at the full clock|ok
CLKOFF|CHECK|onVerifiedFullClock(): the registers' word, no count|ok
CLKOFF|CHECK|xipTimingTrusted(): the registers' word, no count|ok
CLKOFF|CHECK|the flash on its full timing|ok
CLKOFF|CHECK|the ROSC's randomisation off all the same (roscRandomisationOff)|ok
CLKOFF|DONE|ok=9|fail=0
```
