# 52_i2c_lcd1602

A 16 x 2 character LCD on the usual PCF8574 backpack: the top line cycles through a few
messages, the bottom line shows the uptime, and the cursor blinks for the first seconds
of every minute. pico-examples' `i2c/lcd_1602_i2c`.

## What it shows

- **`Chips::Lcd1602`** (`Chips::Hd44780Pcf8574<16, 2>`, also `Lcd2004`;
  `kvasir_devices/src/kvasir/Devices/I2C/chips/Hd44780Pcf8574.hpp`), new for this
  example. The LCD sits behind an 8-bit port expander, so every byte to the LCD is four
  bytes on the bus (a nibble with E up, E down, the other nibble twice); the description
  encodes that, its `Init` is the HD44780's 4-bit initialisation by instruction, and a
  `Line` write group (one item per row) sends the row's DDRAM address and sixteen
  characters in one 68-byte transaction. The I2C queue's element size is raised to fit.
- **`Text::of("...")`** pads to the row; `set<Line>(row, text)`, `set<Control>(...)`
  (on / off / cursor / blink), `set<BacklightOn>(bool)`. The five messages are centred
  into a `constexpr` table of rows at build time, and a message wider than
  `Lcd1602::ColumnCount` is a `static_assert`, not a silently cut row.
- **The uptime as a duration**: `std::chrono::seconds` split by `std::chrono::hh_mm_ss`
  into a row by a `constexpr` function whose output is checked at build time.
- **A chip with no reads**: the engine's `link()` is the whole story -- `answering` once a
  write was acknowledged, `absent` for a display that is parked and probed like a sensor.

## Wiring

An LCD1602 with an I2C backpack on the I2C header (0x27; `Kvasir::Engine::At<0x3F>` for the
PCF8574A kind). Most backpacks are 5 V parts: power from 5 V, and the RP2350's 3.3 V
signals are fine for the PCF8574's inputs as long as the backpack's pull-ups go to 3.3 V
(or are removed and the bus's own used).

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
52_i2c_lcd1602: LCD1602 (16 x 2) at 0x27 on I2C1, a message every 2s
LCD1602 at 0x27: up
up 10s: 15 line writes, present true, 0 errors
```
