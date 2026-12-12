# 47_i2c_bmp280

A Bosch BMP280 on the I2C header, read once a second: temperature, pressure and the
altitude that pressure means. The chip is a description run by the generic I2C device
engine. pico-examples' `i2c/bmp280_i2c`.

## What it shows

- **`Kvasir::I2C::Device<I2c, Clock, Chip>`** (`kvasir_devices/src/kvasir/Devices/I2C/`,
  moved there from i2c_testing for this example): one driver for any I2C chip that is a
  *description*. The engine runs the chip's bring-up script, keeps each read group at its
  period, decodes into the chip's `Sample`, retries, rejects, and sits on
  its own presence policy for the absent-device parking. 19 is the smaller
  form it generalises.
- **The description** `Chips::Bmp280` (`chips/Bme280.hpp`, the BME280 with humidity off):
  soft reset, the id register checked in `setup()`, 26 trimming bytes into `State`, one
  burst read a second compensated with the datasheet's integer code.
- **The loop's side**: `fresh()`, `latest()`, `valid()`, `samples()`, `rejected()`,
  `identified()`, `state()`, `errors()`.
- **A different address is a config**: `Device<..., Chips::Bmp280, Kvasir::Engine::At<0x77>>`.

## Wiring

A BMP280 (or BME280: use `Chips::Bme280`, and the sample gains humidity) breakout on the
I2C header, SDO low for 0x76.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
47_i2c_bmp280: BMP280 at 0x76 on I2C1, every 1s
BMP280 at 0x76: up
23.41 degC, 96523 Pa (412.3 m above sea level)
```
