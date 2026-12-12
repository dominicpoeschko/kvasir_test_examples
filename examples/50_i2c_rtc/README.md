# 50_i2c_rtc

A real-time clock chip on the I2C header, read once a second. A DS1307 whose oscillator is
stopped (a new module, a flat backup cell) is set from the build's date and time; a
DS3231 is one line away. pico-examples' RTC-chip examples (`i2c/pcf8523_i2c`; the PCF8523
itself is a description added with 52).

## What it shows

- **`Chips::Ds1307` / `Chips::Ds3231`** (`kvasir_devices/src/kvasir/Devices/I2C/chips/Ds1307.hpp`):
  the seven BCD registers as a read group with a `halted` flag, a write group that sets
  all seven with the oscillator running; the DS3231 adds a temperature group.
- **`set<SetTime>(time)`** once, when the chip reports it is stopped; the engine writes it
  on the next free turn and the following read shows the new time.
- **The build as a clock**: `__DATE__` / `__TIME__` parsed by a `consteval` function into
  a namespace-scope `buildTime`, with a `static_assert` on every field; a string the parser
  does not understand is a build error, not a wrong time on the bus.

## Wiring

A DS1307 or DS3231 module on the I2C header (0x68); a 3.3 V module, or level shifting for
a 5 V one. 100 kHz on the bus for the DS1307.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
50_i2c_rtc: DS1307 at 0x68 on I2C1
DS1307 at 0x68: up
oscillator stopped: setting the clock to the build time, 2026-09-06 14:03:07
2026-09-06 14:03:08
2026-09-06 14:03:09
```
