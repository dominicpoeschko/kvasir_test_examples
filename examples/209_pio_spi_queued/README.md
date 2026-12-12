# 209_pio_spi_queued

The W5500 on `Kvasir::SPI::PioSpiQueued` (chip_rp_common `PioSpiQueued.hpp`): a queued SPI master made of a PIO
state machine and two DMA channels, with the same front and QueueCore as the PL022's `SPIQueued`. What differs is
where MISO is sampled. The PL022 samples at the rising edge; on this board the bit is still in transition there above
~42 MHz (wiznet_playground, 2026-08-04). This master samples during the next bit, 5 or 6 machine cycles after the
falling edge that put it out, chosen at compile time from the board's measured round trip (`misoRoundTripMinNs` /
`MaxNs`; here 14 / 18 ns, measured by 208_w5500_pio_spi_probe). Pico 2 + W5500 only (`EXAMPLES_BOARD=pico2_w5500`).

## What it shows

- **The master in a Startup list beside its DMA**: the machine with its program, pins (SCK side-set, MOSI `out`, MISO
  `in` with the input synchroniser bypassed) and the two DMA channels as claims. `Spi::rateHz` (clk_sys / 4) and
  `Spi::sampleLag` (5 at 150 MHz) are checked with static_asserts.
- **`Spi::setup(mode3, ceiling)`**: one rate and SPI mode 3 (SCK idles high). Another mode is a compile error naming
  `onlyMode3OnThePioSpiMaster`, and a ceiling below the rate one naming `rateOutOfReach`.
- **A register read through the polled path**: a 3-byte command and 1 byte of reply (VERSIONR, reads 4), run inside
  submit(). The polled path loads every machine frame whole (at most four bytes, the FIFO's depth) before its go, so
  nothing has to keep pace with the bus whatever the build's speed.
- **Long requests by DMA**: a 264-byte pattern written into socket 0's TX buffer and read back in one request each,
  then read back again in 4-byte polled requests.
- **Stalls are failures, never wrong data**: a machine stall in the middle of a frame (FDEBUG TXSTALL / RXSTALL) is
  reported as an overrun and the request fails; `Spi::overruns()` stays 0 in a clean round.

## Expected log

Every 5 s a round (measured 2026-11-05, sanitize, on the W5500 board, 0 UB):

```
209_pio_spi_queued: the W5500 on PIO0 SM0, 37500000 Hz, MISO sampled 5 cycles after the falling edge
PIOSPIQ|CHECK|VERSIONR reads 4 (polled)|ok
PIOSPIQ|CHECK|264-byte pattern written (DMA)|ok
PIOSPIQ|CHECK|264-byte pattern read back by DMA|ok
PIOSPIQ|CHECK|the pattern read back in 4-byte polled requests|ok
PIOSPIQ|CHECK|no frame stalled in the machine|ok
PIOSPIQ|DONE|ok=5|fail=0|transfers 69|overruns 0
```

At 150 MHz the bus runs 37.5 MHz, as the PL022 does on this tree. The gain is at 250 MHz (wiznet_playground):
62.5 MHz, sampled 6 cycles (24 ns) after the falling edge.
