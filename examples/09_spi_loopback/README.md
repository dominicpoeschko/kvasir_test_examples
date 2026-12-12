# 09_spi_loopback

SPI0 on the SCK/MO/MI header pins, 1 MHz mode 0. Once a second 16 bytes go out on MOSI while
MISO is captured; with a jumper from MO to MI the two match.

## What it shows

- **`HW::SpiStack<1'000'000, Mode::mode0>`** (`common/Buses.hpp`): the DMA controller with
  two channels and the queued SPI master `Kvasir::SPI::SPIQueued` on them (`Bus::Queued`),
  transmit and receive both by DMA, one channel each (`SpiDmaConfig::channelA` / `channelB`).
  The clock divider is computed at compile time and never overshoots the requested rate. Pins
  the instance cannot reach are rejected.
- **A raw full-duplex request**: `Request{.setup, .tx, .rx, .callback}` with no `Lines` (a
  loopback has no chip select). Asynchronous; the buffers must stay put until the callback
  ran. A request of only `.tx` is the transmit-only form; a short one (wire time at most
  `pollUpTo`) completes inside `submit()` (example 196) - 16 bytes at 1 MHz go by DMA.
- **The result in the callback** (the RX DMA interrupt): `Bus::Outcome::ok`, or `failed` - the
  RX FIFO overran, or the master's own timeout ended a transfer that never completed; the
  received bytes cannot be trusted. `Bus::Queued::turn()` in the loop runs those timeouts.
- **Chip select** is a device's: its `Lines` in the request (`SPI::ChipSelect`, 54..56).

## Wiring

A jumper from **MO** (GPIO23) to **MI** (GPIO20). Without it MISO floats and the log says
`mismatch`.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
09_spi_loopback: SPI0 SCK GPIO22 / MOSI GPIO23 / MISO GPIO20 at 1000000 Hz, jumper MO-MI, a round every 1s
round 1: loopback OK, 16 bytes match
round 2: loopback OK, 16 bytes match
```

The LED is on for the duration of a transfer (a few hundred microseconds).
