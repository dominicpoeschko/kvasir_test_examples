# 51_i2c_ht16k33

A four-digit seven-segment display on an HT16K33 backpack shows the uptime as MM:SS with
a blinking colon; every ten seconds the brightness steps down and the chip's blink mode
cycles. pico-examples' `i2c/ht16k33_i2c`.

## What it shows

- **`Chips::Ht16k33`** (`kvasir_devices/src/kvasir/Devices/I2C/chips/Ht16k33.hpp`), new
  for this example: a write-only chip on the I2C device engine. No registers, no read
  groups; `Init` is four command bytes (oscillator, row/int, display on, dimming), and
  the application sets three write groups: `Display` (the 16-byte RAM), `Brightness`
  (0..15) and `Blink`. The latter two have `Initial` values the engine writes at bring-up
  and again whenever the display comes back after being unplugged; the example starts its
  own state from the same `Brightness::Initial` / `Blink::Initial` and steps the blink
  mode with `std::to_underlying`. The MM:SS digit split is a `constexpr` function checked
  by `static_assert`.
- **`Ht16k33::fourDigits(digits, colon, dots)`**: the segment table and the Adafruit
  backpack's row layout (digits in rows 0, 1, 3, 4; the colon in row 2).
- **Coalescing**: a value set several times between the engine's turns goes out once.

## Wiring

An Adafruit 7-segment backpack (or any HT16K33 board) on the I2C header, address 0x70.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
51_i2c_ht16k33: HT16K33 at 0x70 on I2C1, a step every 10s
HT16K33 at 0x70: up
00:10: brightness 11/15, blink 1 (20 display writes, present true)
```
