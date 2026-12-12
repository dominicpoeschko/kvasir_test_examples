# 40_pio_squarewave

One four-instruction program, four state machines: each runs the same square-wave
program on its own pin with its own divider, so four frequencies come out of one copy of
the program. Every three seconds one machine is paused for a second. pico-examples'
`pio/squarewave`, times four.

## What it shows

- **A program shared by state machines.** Every `StateMachine` on the same program at the
  same offset provides the same instruction slots, tagged with the program's identity
  (`chip/rp_common/PIO.hpp`, new for this example); Startup merges them. A different
  program on overlapping slots is still a build error, as is a second machine on SM0.
- **One divider per machine** as a `double` template argument: 2.5, 5, 10 and 20 give
  15 MHz, 7.5 MHz, 3.75 MHz and 1.875 MHz from a four-cycle loop. The frequencies are a
  `constexpr` table computed from the configs, with `static_assert`s on the ratios and on
  every divider fitting the 16.8 register.
- **`set pindirs` in the program**: the direction is the program's; the driver maps the
  pin.
- **`setEnabled()` per machine** while the program stays loaded: the four machines are a
  `std::tuple`, and an index-sequence fold picks machine `n` instead of a `switch`.

## Wiring

An oscilloscope or a frequency counter on `pio_out0..3` (D10..D13 on the Feather,
GPIO10..13 on the Pico 2).

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
40_pio_squarewave: one 4-instruction program at offset 0 on PIO0 SM0..SM3
SM0 15000000 Hz, SM1 7500000 Hz, SM2 3750000 Hz, SM3 1875000 Hz
SM0 paused for 1s
SM1 paused for 1s
```
