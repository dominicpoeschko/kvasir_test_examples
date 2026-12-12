# 18_oled_dashboard

A small instrument on the 128 x 32 OLED: the chip temperature as a number, A0 as a bar
gauge, the uptime, and the cost of every frame in the log.

## What it shows

- The display path of `17_oled_hello` with the ADC of `06_adc` feeding it.
- **`gfx::widgets::hBar`** for a bar gauge in a `Rect`; **`Sans::Line::pushFixed`** for a
  reading with one decimal.
- **Measuring a frame**: the draw time on this core (the gfx mono path) as a
  `std::chrono::microseconds` the log prints with its unit, and the frame
  rate the bus actually delivers. The I2C transfer runs on the interrupt; the loop only
  pays for the drawing.
- **A page draws from a struct**: `Readings` is sampled by the loop, `page()` only reads
  it. The same function could render on a host framebuffer. The temperature travels in it
  as an mp-units `HW::Celsius`, so the page and the log line each take the number out at
  their own site; the percentage is rounded once, for both.
- **The periods are named constants the first line prints** (`SamplePeriod` 100 ms,
  `StatsPeriod` 2 s), kept by `HW::Every<Clock>` (`common/Periodic.hpp`).

## Wiring

The OLED on the I2C header. A0 open floats mid-scale; a potentiometer between 3V3, A0
and GND moves the bar.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
18_oled_dashboard: temperature, A0 and uptime on the OLED, a sample every 100ms, stats every 2s
27.3 C, A0 48 %, 20 frames in 2s, draw 690us per frame, oled present true errors 0
```
