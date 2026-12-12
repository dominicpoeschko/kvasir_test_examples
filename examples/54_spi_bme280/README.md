# 54_spi_bme280

Two sensors on one SPI bus with a chip select each: a Bosch BME280 (temperature,
pressure, humidity, once a second) and an InvenSense MPU-9250 (accelerometer and gyro,
fifty times a second). Each is brought up and identified on its own, and one that is not
connected is probed once a second without disturbing the other. pico-examples'
`spi/bme280_spi` and `spi/mpu9250_spi`.

## What it shows

- **`Kvasir::SPI::Device<Master, Clock, Chip, Cs>`** (`kvasir_devices/src/kvasir/Devices/SPI/Device.hpp`):
  the I2C chip-description engine on an SPI bus (since 2026-09-26; `SPIDeviceBase` before). The
  engine walks the description - Identity checked first, Init, read groups at their rates,
  bring-up again after faults - and `SPI::Transport` turns each step into one request on the
  queued master (`chip/rp_common/SPIQueued.hpp`), which drops and raises the chip select itself
  and sets the part's mode and clock per request. SPI has no acknowledge: a part counts as
  present when its Identity matches, so an empty socket (MISO floating) never reads as a part.
- **`Kvasir::SPI::Chips::Bme280`** and **`Chips::Mpu9250`** (`kvasir_devices/src/kvasir/Devices/SPI/chips/`):
  the BME280 is the I2C description plus its SPI mode and clock (the read bit in the address
  byte is the transport's), the MPU-9250 a description of its own at 1 MHz, mode 3.
- **Two chip selects, one bus**: both are outputs (high) in the application's `PinConfig`;
  the log names them through `Kvasir::Io::pinNumber(Pin::spi_cs{})`.
- **Quantities**: the readings go through `common/Units.hpp` (`acceleration(raw)`,
  `rate(raw)`), and the LED's "upside down" threshold is `0.5F * StandardGravity`, compared
  as an acceleration rather than as a raw count.

## Wiring

Both breakouts on the SPI header (SCK, MOSI to SDI, MISO to SDO); the BME280's CS to
`spi_cs` (D25 on the Feather, GPIO13 on the Pico 2), the MPU-9250's NCS to `spi_cs2`
(D24 / GPIO14). Either one alone is fine.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
54_spi_bme280: BME280 on CS GPIO25, MPU9250 on CS GPIO24, SPI0 at 1000000 Hz
BME280: 23.41 degC, 96523 Pa (412.3 m), 41.250 %RH (5 samples, 0 errors)
MPU9250: accel 0.07 -0.20 9.75 m/s2, gyro -0.0 0.0 0.0 deg/s, 26.53 degC, 50 samples/s
```
