# 92_pio_foreign_pad

A PIO state machine counts the edges of a clock that another peripheral drives out of the same
pin. GPOUT0 puts clk_sys / 10 on the board's clock output pin (as in 42); a state machine maps
that pin as its `in` pin but leaves the pad to the clock block, and counts rising edges for a
100 ms gate timed by the TIMER. Every second it checks the count against the GPOUT's rate, then
switches the GPOUT off (LED off) and checks the next count is zero.

## What it shows

- **`foreignPads`** in a `Pio::StateMachine` config (`chip/rp_common/PioStateMachine.hpp`): input
  pins (in pins, the jmp pin) whose pads belong to someone else. The machine maps them and reads
  them, but writes neither their function, nor their pull, nor their GPIO overrides, nor their
  direction. A PIO sees every pad's input whatever its function ("the input is always connected,
  so the PIOs can always see the state of all pins": RP2350 datasheet 9.4, RP2040 datasheet
  2.19.2), as long as the owner keeps the pad's input enabled - every Io pin action does.
- **The pin as a Startup resource**: `Clocks::Output` configures the pad and so provides it; the
  state machine only claims it. Take `ClockOut` out of the Startup list and the build fails
  (`Diagnostics::Unprovided`); drop `foreignPads` and it fails too, both provide the pad
  (`Diagnostics::DoubleProvide`) - checked with syntax-only compiles of both variants.
- **What a foreign pad refuses at compile time**: being an output (set/out/side-set pin), a pin
  the machine does not map, `pullUpPins`/`pullDownPins`/`outputInverted`/`oeInverted` (those are
  written by the pad's pin action, which a foreign pad does not get). `inputSyncBypass` stays
  allowed: it is the PIO's own register. (chip_rp_common `tests/firmware_bad/foreign_pad_*.cpp`)
- **A gated edge counter in three instructions** (`wait 0 pin 0`, `wait 1 pin 0`, `jmp x--`),
  X preset to `~0` and read out of band with `mov isr, ~x` and `push` through `execWait()`.
- **The pad's FUNCSEL read back** at every check: still the GPOUT function (9 on the RP2350, 8 on
  the RP2040) while the PIO counts it.

## Wiring

None. The pin is the board's `clk_out` (Feather: D13 = GPIO13, Pico boards: GPIO21); it carries
the clock while the check runs, so leave nothing on it that minds 15 MHz.

## Expected log

Feather RP2350 (150 MHz, GPOUT 15 MHz):

```
92_pio_foreign_pad: GPOUT0 on GPIO13 at 15000000 Hz, counted by PIO0 SM0 for 100ms
FOREIGN|CHECK|gpout on|funcsel 9|1499994 edges in 100000 us|expected 1500000+-31|ok
FOREIGN|DONE|ok=1|failed=0
FOREIGN|CHECK|gpout off|funcsel 9|0 edges in 100000 us|expected 0+-0|ok
FOREIGN|DONE|ok=2|failed=0
...
FOREIGN|DONE|ok=70|failed=0
```

Run on the Feather (Base Black, sanitize) on 2026-10-02: 70 of 70 checks, 0 sanitizer reports;
the 36 counts with the GPOUT on lay between 1 499 988 and 1 500 004.
The count is within two microseconds' worth of edges of the TIMER's gate (the gate's start and
end are read next to the enable writes). A `FAIL` line names the funcsel it found and the count.
On the RP2040 boards: GPIO21, 12.5 MHz, funcsel 8.
