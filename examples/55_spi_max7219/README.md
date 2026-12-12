# 55_spi_max7219

An eight-digit seven-segment display on a MAX7219 shows minutes and seconds since boot
and breathes its brightness over a minute. A write-only SPI device. pico-examples'
`spi/max7219_8x7seg_spi`; the 8 x 8 matrix example is the same driver with `Decode = 0`
and `setRow()`.

## What it shows

- **`Kvasir::SPI::Max7219<Spi, Clock, Cs, Modules, Decode>`**
  (`kvasir_devices/src/kvasir/Devices/SPI/chips/Max7219.hpp`), a description on the SPI
  device engine (`SPI/Device.hpp`) since 2026-09-26: the
  bring-up as a table of (register, value) frames sent to every cascaded module, a
  shadow of the eight digit registers per module, and writes only for the digits that
  changed, one register across the whole chain per frame.
- **`setNumber()`, `setDigit()`** with the BCD decode codes (`Dash`, `Blank`, `Point`),
  **`setIntensity()`**; `setRow()` for a matrix.
- **A device that cannot answer**: no MISO pin in the SPI config (`NotUsed`), and
  `answering()` means the frames went out.
- **The uptime is a `std::chrono::seconds`**, split with `hh_mm_ss`; the module count is
  one constant shared by the driver alias and the log, and the CS pin's number comes from
  `Kvasir::Io::pinNumber`.

## Wiring

A MAX7219 module's DIN to MOSI, CLK to SCK, CS to `spi_cs` (D25 on the Feather, GPIO13
on the Pico 2). Most modules are 5 V parts and take 3.3 V signals.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
55_spi_max7219: 1 x MAX7219 on CS GPIO25, SPI0 at 5000000 Hz, status every 10s
10s: answering true, 0 errors, pending true
```

`pending true`: the status line comes right after the tick has set new digits, before `display.turn()` has sent
them (seen on the Feather and the Pico, 2026-11-02, before and after the queued master's polled path).
