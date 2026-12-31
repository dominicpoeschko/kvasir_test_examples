# 247_i2c_ktd2026

An RGB LED on a Kinetic KTD2026 that blinks and breathes by itself. Every 5 s the program sets one colour with its flash
timing; between two of them nothing is written, the part's own flash timer and ramps run the LED.

## What it shows

- **A colour is `{r, g, b}` and, when it is not steady, `{.period, .on, .rise, .fall}`** (`Chips::Ktd2026::Rgb`,
  `::Flash`) as `std::chrono` durations: `{0, 0, 16}` is a steady blue, `{0, 0, 16, {.period = 1664ms, .on = 832ms,
  .rise = 768ms, .fall = 768ms}}` a breathing one. `on` is the lit time of a cycle, the rise included. A level is 1..192
  for 0.125..24 mA, 0 is off.
- **One write group, seven transactions of one register each**: ramp times (0x05), the three currents (0x06..0x08),
  flash period (0x01), on-timer 1 (0x02), then channel control (0x04), which makes a lit channel "always on" or puts it
  on flash timer 1.
- **The times are the part's steps**: the period 128 ms, then 384 ms .. 16.384 s every 128 ms; the on-time in 1/256 of
  the period; rise and fall 2 ms, then 128 ms .. 1.92 s. The driver rounds to the nearest and clamps; `periodCode()`,
  `periodOfCode()`, `onCode()` and `rampCode()` are `constexpr`, so the `static_assert`s say what a colour becomes.

## Wiring

A KTD2026 (address 0x30) on the board's I2C header with a common-anode RGB LED on D1 (red), D2 (blue) and D3 (green),
the driver's default `Wiring`. Without one the example still runs and logs its five colours.

## Expected log

Not run on a board yet; the lines below follow from the code. With the part:

```
boot: test_examples(... 247_i2c_ktd2026_release_log/size ...) reset cause: ...
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
247_i2c_ktd2026: KTD2026 at 0x30 on I2C1, a colour every 5s
steady blue: steady (0 colour writes, ...)
breathing blue: period 1664ms (runs 1664ms), on 832ms (128/256), ramp codes 6/6 (... colour writes, answering)
blink red: period 1s (runs 1024ms), on 500ms (125/256), ramp codes 0/0 (... colour writes, answering)
short green flash: period 2s (runs 2048ms), on 128ms (16/256), ramp codes 0/0 (... colour writes, answering)
dark: steady (... colour writes, answering)
```

and the LED shows each for 5 s. Without the part: `i2c device 0x30 not responding (3 NAKs in a row) -- probing every 1s
.. 30s` once, and the same five lines go on with no write counted.
