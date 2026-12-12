# 48_i2c_mpu6050

An MPU-6050 accelerometer / gyroscope sampled fifty times a second through the I2C
device engine; once a second the log shows the raw axes, the tilt the accelerometer
implies, the temperature, and how many samples arrived. Tilt the board more than 20
degrees and the LED comes on. pico-examples' `i2c/mpu6050_i2c`.

## What it shows

- **`Chips::Mpu6050`** (`kvasir_devices/src/kvasir/Devices/I2C/chips/Mpu6050.hpp`): the
  bring-up script (reset, wake with the X-gyro PLL, `WHO_AM_I` checked in `setup()`,
  100 Hz sample rate with the 44 Hz filter, 2 g and 250 dps ranges), then 14 bytes every
  20 ms decoded into accel, temperature and gyro.
- **`seq<Group>()` and `fresh()`**: the sample counter, so the loop knows how many samples
  arrived between two log lines without touching the interrupt.
- **Units**: 16384 LSB/g, 131 LSB/(deg/s); `temperatureCenti()` from the die sensor.

## Wiring

An MPU-6050 breakout (GY-521) on the I2C header; AD0 low for 0x68.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
48_i2c_mpu6050: MPU6050 at 0x68 on I2C1, a sample every 20ms, logged every 1s
MPU6050 at 0x68: up
accel 0.07 -0.20 9.75 m/s2 (roll -1.2, pitch -0.4 deg), gyro -0.0 0.0 0.0 deg/s, 26.53 degC, 50 samples/s
```
