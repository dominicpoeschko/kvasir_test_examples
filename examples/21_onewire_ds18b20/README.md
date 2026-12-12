# 21_onewire_ds18b20

A DS18B20 / MAX31820 temperature sensor on a 1-Wire bus, bit-banged on one GPIO. The
Kvasir take on pico-examples' `pio_onewire`, without the PIO.

## What it shows

- **kvasir_devices' `Kvasir::OneWire<Clock, Pin, BufferSize>`**: the bus as a state
  machine polled from the loop: the 480 us reset pulse, the presence pulse, bits in 64 us
  slots, with the few microsecond-scale waits done through `Clock::delay`.
- **`Kvasir::Max31820<OneWire, Clock>`**: the sensor's cycle over the bus: skip ROM,
  convert, wait 800 ms, read the nine-byte scratchpad, check the CRC. It acquires and
  releases the bus around each transaction, so another device could share it.
- **A bidirectional pin**: driven low or released to the external pull-up, switched at
  run time with `makeOutput` / `makeInput`.

## Wiring

The sensor's data pin on `onewire` (Feather: D6) with a 4.7 k resistor to 3V3, GND to
GND, VDD to 3V3. Parasite power is not supported.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
21_onewire_ds18b20: DS18B20 on GPIO6, one reading every 1s
23.19 C (raw 371, line #1)
```

The count is of log lines: the driver keeps the last CRC-checked reading until the next
conversion has been read back (about 800 ms), so a line can repeat a reading.

Without a sensor: `no reading: no sensor answered the reset pulse, or the CRC failed`.
