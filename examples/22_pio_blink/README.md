# 22_pio_blink

A PIO state machine blinks the LED on its own; the CPU pushes a new half period into the
machine's FIFO every three seconds. pico-examples' `pio_blink`, on a generic
state-machine driver.

## What it shows

- **A PIO program of your own**: `BlinkProgram.hpp` next to `main.cpp`, written with the
  compiler's PIO assembler (`chip/rp_common/pio/Asm.hpp`): `Kvasir::Pio::assemble` runs the
  instruction calls at compile time, and `Kvasir::Pio::Program` makes a type with the
  instructions and the wrap points. No build step.
- **`Kvasir::Pio::StateMachine<Program, Config>`** (`chip/rp_common/PioStateMachine.hpp`,
  added for this example): the Startup list loads the program, maps the pins
  (`setPins`, `outPins`, `sidesetPins`, `inPins` as lists of pin types), sets the divider
  and the shift registers, sets the pin directions and starts the machine. Two machines on
  one instruction slot, two programs overlapping in memory, or a pin owned by two
  peripherals are build errors.
- **The FIFO as the interface**: `tryPush()` from the loop, `pull noblock` in the program,
  so the rate is live and stays put when nothing is pushed. A push the FIFO refuses is
  retried on the next turn with the same rate, not skipped.
- **What a PIO is for**: the timing is exact to the cycle and costs the CPU nothing.
- **The words are a `constexpr` table** (`HalfPeriods`, one per rate), with a
  `static_assert` that no rate is so fast that the loop overhead subtraction wraps.
  `HalfPeriod.hpp` (shared with `76_ws2812_gpio37`) holds the arithmetic: the on-time is
  X + 3 cycles and the off-time X + 5, so the overhead of 4 per half period is an average,
  and it is asserted against the program's instruction count (2 X + 8 = every instruction
  once plus the two countdowns).

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
22_pio_blink: PIO0 SM0 runs the blink program (8 instructions at offset 0) on the LED pin
blink at 1 Hz for 3s: half period 74999996 cycles
blink at 2 Hz for 3s: half period 37499996 cycles
```

The LED blinks at 1, 2, 5, 10 Hz in turn, three seconds each.
