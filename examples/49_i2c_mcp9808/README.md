# 49_i2c_mcp9808

A Microchip MCP9808 temperature sensor with its alert limits. The engine reads it four
times a second; the first reading sets the upper and lower limits two degrees around it
and the critical limit ten above, and every reading after that carries the chip's three
comparison flags. Warm the sensor with a finger: "above upper" and the LED.
pico-examples' `i2c/mcp9808_i2c`.

## What it shows

- **`Chips::Mcp9808`** (`kvasir_devices/src/kvasir/Devices/I2C/chips/Mcp9808.hpp`):
  manufacturer and device ids checked in `setup()`, 0.0625 degC resolution, the
  temperature register's three alert bits decoded into the sample.
- **A write group with items**: `Mcp9808::Limits` (added for this example) has three
  items, upper / lower / critical, each a 13-bit temperature in the chip's format.
  `set<Limits>(item, temperature)` marks it dirty; the engine writes it on its next free turn;
  `writes<Limits>()` and `pending()` show it happening.
- **The reading is a quantity**: `t.temperature` is the device package's integral
  centi-degree quantity (`Kvasir::Units`), logged raw with its unit symbol and next to it
  as a float through `celsius()`; the limits are that quantity plus a delta, no unit stripped
  and put back.
- **Flags without an alert pin**: the comparisons are made by the chip whatever the ALERT
  output is configured to, so the sample says which side of each limit it is on.
- **"Once a second" as arithmetic on durations**: the readings between log lines are
  `1s / Temperature::Period`, with a `static_assert` that the division is exact.

## Wiring

An MCP9808 breakout on the I2C header; A0..A2 low for 0x18.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
49_i2c_mcp9808: MCP9808 at 0x18 on I2C1, read every 250ms, logged every 1s
MCP9808 at 0x18: up
limits: upper 25.43, lower 21.43, critical 33.43 degC
raw 2343 c`C | 23.43 degC (3 limit writes, false pending)
raw 2568 c`C | 25.68 degC above upper (3 limit writes, false pending)
```
