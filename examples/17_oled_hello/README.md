# 17_oled_hello

Text and shapes on a 128 x 32 SSD1306-family OLED on the I2C header, drawn with
the gfx library. The Kvasir take on pico-examples' `ssd1306_i2c`.

## What it shows

- **`common/Oled.hpp`**: the OLED as `Kvasir::I2C::Device<I2c, Clock, Chips::Ssd1315<Panel>>`
  (kvasir_devices) on the queued I2C bus of `common/Buses.hpp` (`HW::I2cBus<Clock>`). On
  the engine's presence policy, so an absent module is parked after three NAKs and probed
  every 1..30 s; the program runs with or without the display.
- **`HW::Every<Clock>`** (`common/Periodic.hpp`) for both periods, in its two dialects:
  the statistics catch up after a stall (`due()` advances by one period), the frame
  schedule restarts from now (`skipTo`) when the display could not take a frame, so a
  display coming back does not get a burst.
- **`gfx::MonoFrame<Panel, Traits>`**: draw a whole frame into the driver's own page RAM (the
  SSD1306 layout, eight vertical pixels a byte) and hand it to the driver. `frame()`
  returns false without drawing while the previous frame is still on the wire.
- **The drawing API**: `clear`, `rect`, `fillCircle`, and `Text::draw` with a literal
  checked against the face at compile time (`Sans::lit<"Hello, Kvasir">`) or a
  `Sans::Line` composed at run time (`push`, `pushInt`).
- **`gfx::MonoCrispTraits`**: coverage thresholded instead of dithered, which is what
  small text on a one-bit panel wants.
- **A checked-in face**: `gfx/fonts/Sans14.hpp` (DejaVu Sans 14 px) needs no generator;
  `mcufont_generate()` in CMake turns any TTF into another.

## Wiring

An SSD1306 / SSD1315 128 x 32 module on the STEMMA QT connector (0x3C). A 128 x 64 module
is `Height = 64` in `OledConfig`; a 1.3" SH1106 wants `ColumnOffset = 2` and the `Sh1106`
chip policy.

## Expected

The panel shows "Hello, Kvasir" in a border, a ball bouncing along the bottom, the frame
number top right. The log:

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
17_oled_hello: 128 x 32 OLED at 0x3c on I2C1, a frame every 50ms, stats every 2s
oled: present true frames 40 errors 0
```

The LED toggles per frame sent.
