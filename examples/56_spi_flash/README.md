# 56_spi_flash

An external SPI NOR flash (a W25Q, an MX25, any part with the common JEDEC command set).
At boot the JEDEC id says who and how big; then every ten seconds a sector in the second
half of the chip is erased, a page of pattern written, read back and compared, with the
erase and program times in the log. pico-examples' `spi/spi_flash`.

## What it shows

- **`Kvasir::SPI::NorFlash<Spi, Clock, Cs>`** (`kvasir_devices/src/kvasir/Devices/SPI/chips/NorFlash.hpp`):
  the command set (0x9F id, 0x03 read, 0x06 write enable, 0x02 page
  program, 0x20 sector erase, 0x05 status) as asynchronous operations on the queued SPI
  master (`chip/rp_common/SPIQueued.hpp`), which drives the chip select per request. An erase or program is a sequence of frames: write enable, the command, then the
  status register polled every millisecond until the busy bit clears.
- **`busy()`, `takeDone()`, `lastOk()`** from the loop (`takeDone()` is consuming, true once per
  completion, so the loop reads it once per turn); a submit the driver refuses is logged and the
  round abandoned; `jedec().bytes()` from the capacity
  byte.
- **The shape of a flash**: 256-byte pages, 4 KB sectors, erased to 0xFF before a write.

## Wiring

A flash breakout on the SPI header, CS to `spi_cs` (D25 on the Feather, GPIO13 on the
Pico 2). The example writes the first sector of the chip's second half; anything there is
lost.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
56_spi_flash: SPI NOR flash on CS GPIO25, SPI0 at 12500000 Hz, a round every 10s
JEDEC id 0xef 0x40 0x16: 4194304 bytes; test sector at 0x200000
round 1: sector erased in 48ms (ok)
page programmed in 620us (ok)
read back 256 bytes: verified (status 0x00)
```
