# 77_uart_gps

A GNSS module on the UART at 9600 baud 8N1. Every byte the UART receives goes through two
framers from kvasir_devices: `Kvasir::Gnss::Nmea` logs GGA and RMC, which every receiver sends,
and `Kvasir::Gnss::Ubx` catches the UBX frames of a u-blox receiver. The example asks a u-blox
for UBX-NAV-PVT every two seconds until it acknowledges, then logs the decoded fix once a second.
The LED is on while there is a fix. It is the UART twin of `53_i2c_gps`. The UART is a DMA stream
(`Kvasir::UART::UartStream`, `chip/rp_common/UARTStream.hpp`; 106_uart_dma_stream shows it on its own):
the framers read the receive ring in place, nothing is copied byte by byte (moved from the queue UART on
2026-10-04, dominic's decision once 106 had run on the Feather).

## What it shows

- **`Kvasir::Gnss::Nmea` / `Kvasir::Gnss::Ubx`** (`kvasir_devices/src/kvasir/Devices/Gnss/`):
  the framers the I2C GNSS descriptions use, independent of the transport.
  - `push(byte, callback)` takes one byte at a time, here each byte of `Uart::readReserve()`, a
    span of the DMA's receive ring, committed with `readCommit()` once both framers have it.
  - `abandon()` drops a half sentence and a half frame when the stream's loss counters
    (`Uart::rxLost()`: overruns, framing/parity errors, breaks, ring stalls) moved.
- **Two framers on one stream**: a u-blox UART port interleaves NMEA text and UBX binary, and
  each framer skips what the other takes.
- **`Gnss::Ublox::cfgMsg`**: a UBX command built and checksummed at compile time, copied into the
  stream's transmit buffer with `Uart::write()`, and re-sent until UBX-ACK-ACK names it (the module may power up after the board).
- **`Gnss::Ublox::decodeNavPvt`**: the fix in the library's units (`MicroDegree`, `MilliMetre`,
  `MilliMetrePerSecond`). On the NMEA side, `field(Gnss::Gga::satellites)` reads a field by
  its enumerator.

## Wiring

| Module | Board |
|---|---|
| TX | RX (`Pin::uart_rx`, GPIO1 on the Feather) |
| RX | TX (`Pin::uart_tx`, GPIO0 on the Feather) |
| VCC | 3V3 (or 5V if the breakout has its own regulator) |
| GND | GND |

Any 9600-baud NMEA module works: a u-blox NEO-M8N / SAM-M8Q / NEO-6M breakout, a PA1010D or
PA6H on its UART. A module that does not speak UBX never acknowledges, and the log stays on NMEA
with `NAV-PVT not acknowledged`. A cold start needs a view of the sky and a minute or more.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
77_uart_gps: UART0 at 9600 baud 8N1, module TX to board RX (GPIO1), module RX to board TX (GPIO0)
u-blox receiver: NAV-PVT enabled on this UART
GGA 123519.00 UTC: fix true, 4807.03800 N 01131.00000 E, 08 satellites, altitude 545.4 m
RMC 123519.00 UTC, date 230394: status A, 0.022 knots
NAV-PVT 1994-03-23 12:35:19 UTC: fix3d, 8 satellites, lat 48117300 lon 11516666 microdegrees, 545400 mm above sea level, +-2400 mm, 11 mm/s
40 sentences (0 bad, 12 other types), 10 UBX frames (0 bad), 9 NAV-PVT, 0 losses, NAV-PVT on
```
