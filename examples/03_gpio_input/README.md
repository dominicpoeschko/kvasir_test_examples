# 03_gpio_input

A push button read by polling, debounced, driving the LED and a press counter.

## What it shows

- **An input with the pad's pull-up.** `action(Kvasir::Io::Action::inputPU, Pin::button{})`
  in the pin config. `makeInput(pin)` is the floating form; `inputPD` pulls down.
- **Reading a pin.** `get<0>(apply(read(HW::Pin::button{})))` returns the level. With the
  pull-up the pin idles high and reads 0 while pressed.
- **Debouncing.** The level is sampled every 5 ms and taken over once four samples agree,
  so a bouncing contact produces one press and one release. The debouncer is `constexpr`,
  and a `static_assert` runs a bounce through it at build time.
- **Software edge detection** and timing a press with the clock.

## Wiring

A push button between **D5** (GPIO5) and **GND**. No resistor: the internal pull-up does it.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
03_gpio_input: button between D5 (GPIO5) and GND, LED follows it; 20ms to settle
press #1
release after 183ms
press #2
release after 95ms
```

The LED is on while the button is held.
