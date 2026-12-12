# 223_i2c_ina238_or_228

One power monitor description for a board that takes either of two TI parts at one address. The INA238 has 16-bit
results; the INA228 has 20-bit results in 24-bit registers. Both have the same pinout and register map. The monitor
is read once a second at slow, averaged conversions, and the log says which part answered.

## What it shows

- **`Chips::Ina238Or228<Shunt, MaxCurrent, Range, Timing>`** (kvasir_devices `Ina238.hpp`):
  - the identity takes DIEID 238h or 228h (DEVICE_ID mask 0xFEF0), and `Ina238Or228::isIna228(state)` says which;
  - one SHUNT_CAL fits both parts (static_asserted: 500 for 2 mOhm and 10 A);
  - CONFIG.RST at every bring-up, before the configuration.
- **The engine's state counts**, `count(State, step)` (Engine/Device.hpp): the Power group's script reads 0x04,
  0x05 and 0x07 at three bytes, and `count()` narrows them to two on an INA238. One description serves both parts,
  each read at its own widths.
- **The ADC_CONFIG knobs in the Timing type** (`Ina2xxDetail::adcConfig`, Ina228.hpp):
  - `busConversion`, `shuntConversion` and `temperatureConversion` are durations, `averages` is a count;
  - a value that is not one of the part's steps does not compile;
  - `Quiet` here is FFE4h: a new average every 128 x (4120 + 4120 + 540) us, about 1.1 s.
- **DIAG_ALRT's CNVRF is read first**: a frame without a finished average is `unchanged`, so `seq()` steps once per
  average.

## Wiring

An INA238 or INA228 breakout at 0x40 (A0 and A1 to GND) on the board's I2C header (`HW::I2cConfig<>`), with the
shunt in the measured rail.

Without one the device is parked after three NAKs and probed again (19_i2c_bh1750). On the Pico 2 W on 2026-11-16
(no INA fitted), clang sanitize: it booted, ub 0. That board's I2C0 header read SDA and SCL low, so the queue's line
recovery repeated and no NAK came. The run with a part is owed: there is no INA238 or INA228 on the bench. The host
tests (`kvasir_devices/test/i2c/power_io_test.cpp` `ina238Or228()`) cover both parts on a simulated bus.

## Expected log

```
223_i2c_ina238_or_228: INA238/INA228 at 0x40 on I2C0, ADC_CONFIG 0xffe4, SHUNT_CAL 500
INA|no reading yet: starting, 0 NAKs in a row
INA|INA228|bus 12000000µV|shunt ...|current ...|power ...|die ...|seq 1      (with a part)
```
