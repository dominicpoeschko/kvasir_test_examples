# 53_i2c_gps

A PA1010D GNSS module over I2C. The device engine reads the module's NMEA stream in
32-byte chunks; the loop assembles sentences and logs the fix, position, satellites and
altitude from GGA and the date, speed and course from RMC, once a second each. The LED is
on while there is a fix. pico-examples' `i2c/pa1010d_i2c`.

## What it shows

- **`Chips::Pa1010d`** (`kvasir_devices/src/kvasir/Devices/I2C/chips/Pa1010d.hpp`), new
  for this example: a chip that is a byte stream. The read group is a bare 32-byte
  receive every 50 ms (the module answers with line feeds where it has nothing yet); the
  `Command` write group sends a PMTK sentence whose checksum `Pmtk::of("PMTK...")`
  computes at compile time, and its `Initial` one (PMTK314) limits the output to RMC and
  GGA at bring-up.
- **`Chips::Nmea`**: framing over the chunks, the `*hh` checksum, `is("GGA")` and
  `field(n)` over the current sentence; the field positions of GGA and RMC are `enum class`
  enumerators in the example (`Gga::quality`, `Rmc::date`), not literals.
- **Before the fix**: GGA arrives with empty position fields and quality 0; the time is
  the first thing that becomes valid.

## Wiring

A PA1010D breakout (Adafruit Mini GPS) on the I2C header, address 0x10, with a view of
the sky. A cold start takes a minute or more.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
53_i2c_gps: PA1010D at 0x10 on I2C1, 32-byte chunks every 50ms
PA1010D at 0x10: up
GGA 123519.00 UTC: fix yes, 4807.038 N 01131.000 E, 08 satellites, altitude 545.4 m
RMC 123519.00 UTC, date 230394: status A, 022.4 knots, course 084.4
```
