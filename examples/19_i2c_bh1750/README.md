# 19_i2c_bh1750

The smallest I2C device on the engine, and what the engine does when the device is not
there. A BH1750 ambient light sensor is brought up and read five times a second.

## What it shows

- **`Kvasir::I2C::Device<I2c, Clock, Chip, Config>`**: kvasir_devices' one driver for any
  chip that is a description. `Chips::Bh1750` is that description: the power-on, reset and
  mode opcodes, the 180 ms conversion time, the raw / 1.2 scaling, each with its datasheet
  section, and no state machine, because the engine owns it.
- **Presence**: with nothing plugged in the device is parked after three NAKs and probed
  with its first bring-up transaction every 1, 2, 4 .. 30 s (`Presence.hpp`). Plugging the
  sensor in brings it up on the next probe; the application does nothing.
- A `Config` that only sets the address.
- The reading is an mp-units quantity, and so is the LED's threshold (`DarkBelow`, 10 lx):
  the compare happens in the type system; the log line is where a number leaves it.
- **Two rates on one loop**: the LED follows every fresh sample (the sensor's own sample
  counter says when there is one, five times a second); the log line comes once per
  `LogPeriod`, kept by `HW::Every<Clock>` (`common/Periodic.hpp`).
- **The bus's counters**: the queued driver counts every request it accepts for the wire
  (`I2c::transfers()`, in the log line) - one of the counters `queueFeatures.counters` switches
  (kvasir_devices `BusTypes.hpp`, on by default; one switch for the I2C and the SPI master since
  2026-10-25). A config that sets `queueFeatures{.counters = false}` has neither the counters nor
  their increments in the image.

47_i2c_bmp280 is the same shape on a register-style chip with calibration data.

## Wiring

A BH1750 breakout on the I2C header. ADDR low is 0x23 (the default here); ADDR high is
0x5C, in `Bh1750Config`.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
19_i2c_bh1750: BH1750 at 0x23 on I2C1, a sample every 200ms, a line every 1s; LED on below 10 lx
BH1750 at 0x23: up
312.5 lx (raw 375, 5 samples, 0 errors, ... I2C transfers)
```

Without the sensor: `i2c device 0x23 not responding (3 NAKs in a row) -- probing every 1s
.. 30s` once, then `no reading yet: absent, 3 NAKs in a row, 3 I2C transfers` every second
and one probe per 1, 2, 4 ... 30 s - each probe is one transfer, so the two counts rise together. The LED is on below 10 lx.
