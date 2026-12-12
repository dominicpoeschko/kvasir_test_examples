# 216_pin_level_once

A pin's level is written once per list: the RP pin-order guard (chip_rp_common `RegisterAlias.hpp`, on Kvasir_SDK's
`Register::SharedState`, Exec.hpp / Apply.hpp `findStateConflict`). One `apply()` - and one Startup phase, every
entry's `initStepPinConfig` together - runs its writes by register address, highest first, not in the order written.
The SIO's GPIO_OUT_CLR sits above GPIO_OUT_SET and GPIO_OUT_XOR above both (RP2040 0x014 / 0x018 / 0x01c, datasheet
Table 17; RP2350 0x018 / 0x020 / 0x028, Table 17), so `makeOutputInitHigh(p), clear(p)` in one list ended HIGH and
`makeOutput(p), toggle(p)` ended LOW. Such a list is a compile error now that names the pin. The example judges
itself: `PINS|DONE|ok=..|fail=..`.

## What it shows

Four pins, the board's `pio_out0..3` (GPIO10..13 on every board): **High** (`makeOutputInitHigh` in the Startup list),
**Low** (`makeOutput`), **Both** (`makeOutput` and `clear` in one list) and **Idle** (an input with its pull-up, a line
that idles high like a chip select). Every check reads back the SIO's GPIO_OUT and GPIO_OE, the pad (GPIO_IN), and
IO_BANK0's raw edge latches of the pin (INTR EDGE_HIGH / EDGE_LOW: latched until written with a 1, whatever the pin's
function; RP2040 Table 287 and 2.19.2, RP2350 Table 790 and 9.4). A pin that never fell was never low after it was
driven high.

- **The level in the configuring action, from the first instant.** At boot the chip holds IO_BANK0 and PADS_BANK0 in
  reset (BootSequence.hpp), which clears the latches. The pin step's SIO writes go out first (0xd0000000), then the pad
  (PADS_BANK0), then GPIOn_CTRL.FUNCSEL (IO_BANK0, the lowest). So the pin is connected with its level already in
  GPIO_OUT. In main: High reads OUT 1, OE 1, pad 1 and never fell; Low reads OUT 0, OE 1, pad 0 and never rose; Both
  reads low (GPIO_OUT_CLR twice is one register: legal).
- **The same on a line that idles high**, reconfigured at run time:
  - `makeOutputInitHigh` on the pulled-up input: high, no falling edge. Its GPIO_OE_SET goes out before GPIO_OUT_SET,
    but the input's pad output disable (`od`, written by every input action) holds the pin until the pad's store,
    which comes after both.
  - `makeOutput`, then `set()` in an `apply()` of its own: legal and high in the end, but the latch sees the pin dip
    low between the two calls. This case is the control: it shows the latch catches such a dip.
  - `makeOutput` on a pulled-down input whose GPIO_OUT holds 1: low, and no edge at all. The stale 1 never reaches
    the pin, again because of the pad's output disable.
- **The lists that still compile**, each read back with its edges:
  - three pins' levels through GPIO_OUT_CLR, _SET and _XOR in one list (the written bits differ: each pin action
    writes its own bit, and the other pins' zeros write nothing), and five pins in one Startup phase;
  - `makeOutput(p), clear(p)`;
  - an input's configuration (GPIO_OE_CLR) beside its level (GPIO_OUT_CLR): two states, one list;
  - `makeOutput(p), sequencePoint, toggle(p)`: high, what the refused `makeOutput(p), toggle(p)` meant;
  - `makeOutputInitHigh(p)` and then `clear(p)` in two `apply()` calls: low, what the refused list meant.
- **Must-fail**: `-DEXAMPLE216_PIN_FAIL=<n>` builds a refused list. These are the ctests
  `216_pin_level_once_refused_1..3` (label `must_fail`, targets out of `all`): `ctest --test-dir <tree> -L must_fail
  -R 216_`. Each passes only on the guard's message:
  1. `apply(makeOutputInitHigh(High{}), clear(High{}))`, the list that ended high;
  2. `apply(makeOutput(Low{}), toggle(Low{}))`, the list that ended low;
  3. a second Startup entry `AlsoLow` with `clear(High{})` beside `PinConfig`'s `makeOutputInitHigh(High{})`: one phase,
     one `apply()`.

  Case 1's message on the RP2350 (the RP2040 names 0xD0000018 and 0xD0000014; case 2 names GPIO11 and
  GPIO_OUT_XOR / _CLR):

  ```
  two writes in one step reach the same bits of one hardware state through two registers, field(s) gpio_out_clr of
  sio::gpio_out_clr (0xD0000020) and field(s) gpio_out_set of sio::gpio_out_set (0xD0000018): a step runs by register
  address, highest first, not in the order written, so the last one decides. RP SIO GPIO10, its output level:
  makeOutput(pin) and clear(pin) write it low (GPIO_OUT_CLR), makeOutputInitHigh(pin) and set(pin) high
  (GPIO_OUT_SET), toggle(pin) flips it (GPIO_OUT_XOR). Give it once: makeOutputInitHigh(pin) for high,
  makeOutput(pin) for low - or drive the pin in an apply() of its own
  ```

Two chip facts the checks are built around:

- **RP2350 A2, erratum RP2350-E9** (datasheet appendix "Errata", fixed in A3). A pad with its input enabled sits at
  ~2.2 V once it is left between V_IL and V_IH, and the pull-down cannot pull it low. A pin driven high and then made
  a pulled-down input stays high. The first run on the Pico 2 W (CHIP_ID REVISION 2 = A2) showed it: 20 us after
  `inputPD`, the next `makeOutput` latched a falling edge. The pulled-down case therefore drives the pin low first;
  a pad pulled low stays low.
- **High's `rose` at boot depends on what ran before.** The first boot after another image showed `rose 1`. Every
  reset after a run of this image, which leaves GPIO10 high, showed `rose 0`: the pin was high throughout. That fits
  the RP2350's pad isolation latches, which hold a pad through a PADS reset (datasheet 9.7; md l.32760: "resetting
  the PADS and IO registers does not physically return the pad to its reset state"); it is inferred, not measured.
  Only "never fell" is judged.

## Wiring

None. GPIO10..13 must be free: nothing may drive them or pull them low (Idle reads its own pull-up).

## Expected log

Pico 2 W (RP2350 A2, 150 MHz), `216_pin_level_once_sanitize` (2026-11-07, three boots, ok=11 each; then
`kvasir_bench.py ub` = 0):

```
boot: test_examples(0.3.0+44deb2e.dirty 2026-11-07 08:16:30 216_pin_level_once_sanitize/size Clang-23.1.4) reset cause: coreReset
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
216_pin_level_once: GPIO10 makeOutputInitHigh, GPIO11 makeOutput, GPIO12 makeOutput + clear, GPIO13 input with pull-up
PINS|GPIO10|makeOutputInitHigh at boot|OUT 1|OE 1|pad 1|rose 0|fell 0
PINS|CHECK|makeOutputInitHigh at boot: OUT 1, OE 1, the pad high, never fell|ok
PINS|GPIO11|makeOutput at boot|OUT 0|OE 1|pad 0|rose 0|fell 0
PINS|CHECK|makeOutput at boot: OUT 0, OE 1, the pad low, never rose|ok
PINS|GPIO12|makeOutput, clear at boot|OUT 0|OE 1|pad 0|rose 0|fell 0
PINS|CHECK|makeOutput(p), clear(p) in one list (GPIO_OUT_CLR twice): low, never rose|ok
PINS|GPIO13|input, pull-up at boot|OUT 0|OE 0|pad 1|rose 1|fell 0
PINS|CHECK|an input with its pull-up reads high (nothing wired to it)|ok
PINS|GPIO13|pulled up -> makeOutputInitHigh|OUT 1|OE 1|pad 1|rose 0|fell 0
PINS|CHECK|makeOutputInitHigh on a pulled-up input: high, no falling edge|ok
PINS|GPIO13|pulled up -> makeOutput; set|OUT 1|OE 1|pad 1|rose 1|fell 1
PINS|CHECK|makeOutput, then set() in an apply() of its own: high in the end, low in between (the latch saw it)|ok
PINS|GPIO13|pulled down, OUT 1 -> makeOutput|OUT 0|OE 1|pad 0|rose 0|fell 0
PINS|CHECK|makeOutput on a pulled-down input whose GPIO_OUT held 1: low, no edge at all|ok
PINS|GPIO10|clear(High), set(Low), toggle(Both)|OUT 0|OE 1|pad 0|rose 0|fell 1
PINS|GPIO11|clear(High), set(Low), toggle(Both)|OUT 1|OE 1|pad 1|rose 1|fell 0
PINS|GPIO12|clear(High), set(Low), toggle(Both)|OUT 1|OE 1|pad 1|rose 1|fell 0
PINS|CHECK|three pins' levels in one list: each as written, one edge each|ok
PINS|GPIO11|makeOutput(Low), clear(Low)|OUT 0|OE 1|pad 0|rose 0|fell 1
PINS|CHECK|makeOutput(p), clear(p) in one list: low|ok
PINS|GPIO10|makeOutput(High), sequencePoint, toggle(High)|OUT 1|OE 1|pad 1|rose 1|fell 0
PINS|CHECK|makeOutput, sequencePoint, toggle: high (the toggle after the level)|ok
PINS|GPIO12|makeOutputInitHigh(Both); clear(Both)|OUT 0|OE 1|pad 0|rose 0|fell 1
PINS|CHECK|makeOutputInitHigh, then clear() in an apply() of its own: low|ok
PINS|DONE|ok=11|fail=0
```

The LED blinks at 1 Hz after it.

RP2040 (`build_pico`): built warning-free, must-fail ctests pass; not run (no Pico on a probe that day).

## Run it

```
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build_pico2w; T=216_pin_level_once_sanitize
python3 $K flash $B $T && python3 $K wait-for $B $T 'PINS\|DONE' --timeout 20 && python3 $K ub $B $T
```
