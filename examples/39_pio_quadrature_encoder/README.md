# 39_pio_quadrature_encoder

A rotary encoder decoded by a PIO state machine. The machine keeps the absolute step
count in its Y register, updating it on every valid A/B transition and pushing it into
the FIFO continuously; the loop reads the newest count ten times a second and logs
position and delta when they change. pico-examples' `pio/quadrature_encoder`. The same
encoder decoded in a GPIO interrupt is 20_encoder_menu.

## What it shows

- **A program pinned to offset 0** (`.origin 0`): its first sixteen instructions are a jump
  table reached by `mov pc, isr`. `ProgramOffset = 0` in the config; the instruction slots
  are Startup resources, so a second program at 0 on the same instance is a build error.
- **`inPins` as a range**: A and B on two consecutive GPIOs for `in pins, 2`;
  **`inPullUp`** for the switch contacts; **`inShiftRight = false`** because the table
  index is assembled by shifting left.
- **Reading the newest word** of a FIFO that is refilled with `push noblock`: drain
  `rxLevel()` words, then take one more (`readCount()`).
- **The divider as a power knob**: a loop turn is at most ten cycles, so at clk_sys / 100
  the machine still samples 150 000 times a second.

## Wiring

An encoder's A and B to `enc_a` / `enc_b` (D9 / D10 on the Feather, GPIO6 / GPIO7 on the
Pico 2), its common to GND. The pull-ups are the pads'.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
39_pio_quadrature_encoder: PIO0 SM0 decodes A/B on GPIO9/10 at clk_sys/100, 150000 samples/s
position 4, delta 4
position 12, delta 8
position 11, delta -1
```

Four steps per detent on a typical encoder.
