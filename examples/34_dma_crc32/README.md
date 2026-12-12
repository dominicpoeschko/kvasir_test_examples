# 34_dma_crc32

Checksums computed by the DMA controller's sniffer while a channel reads a buffer: CRC-32,
CRC-16/CCITT and a 32-bit sum over 4 KB once a second, each compared with a software
reference and timed; then a message with its CRC-32 appended is verified to the residue,
the way a receiver checks a frame. pico-examples' `dma/sniff_crc`.

## What it shows

- **`Kvasir::DmaCrc::sniff<Sniff, Dma, channel>(bytes)`** (`chip/rp_common/DmaCrc.hpp`),
  extended for this example. The channel moves the buffer byte by byte into a one-byte
  dummy destination; the sniffer accumulates on the way. Nothing is copied.
- **No interrupt needed.** `sniff()` waits on the channel's BUSY bit, so it runs with
  interrupts masked (shown once under a `Core::IrqGuard`) and with a `DmaBase` that has
  no callback slots (`callbackFunctionSize = 0` here). The wait is bounded: `sniff()` returns a
  `Kvasir::Result` - the value, or the `Failure` (`timeout`, `busError`) of a transfer that did not
  finish or hit a bus error; here `value_or(0)` (95 makes both happen).
- **Named presets.** The hardware has two polynomials in normal and reflected form plus a
  sum and a parity; the seed and the result transforms (`OUT_REV`, `OUT_INV`) turn them
  into `Sniff::crc32()` (IEEE 802.3 / zlib / PNG), `crc32Bzip2()`, `crc16Ccitt()`,
  `crc16X25()`, `sum32()`, `parity()`. `calcCrc<CRC_Type::crc16>` from 15 still works.
- **`armSniffer` / `sniffResult`** for a transfer of your own with `sniff` in its
  `ChannelConfig` (35 shows the descriptor form).
- **The residue.** CRC-32 over data followed by its own CRC-32 is a constant, 0x2144DF1C
  with the standard output inversion. Every fifth round the message is corrupted on
  purpose.
- **The references are `constexpr`.** The SDK's bitwise software engines (`Kvasir::Crc::Crc32T<0>`,
  `Crc16Ccitt<0>`) over the
  catalogue's `"123456789"`, and the residue over that message plus its CRC, are
  `static_assert`s; the CRC goes into the message by `std::bit_cast`, and the byte order
  that makes the residue the standard's constant is asserted once.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
34_dma_crc32: sniffer on DMA channel 0, 4096 byte buffer, every 1s
"123456789": CRC-32 0xcbf43926 (expect 0xcbf43926), CRC-16/CCITT 0x29b1 (expect 0x29b1)
interrupts masked: CRC-32 0xcbf43926, match
round 1: CRC-32 0x... in 30us (software 1600us, match), CRC-16 0x... (match), sum 0x... (match)
message + CRC: residue 0x2144df1c, intact
...
round 5: ...
message + CRC: residue 0x..., CORRUPT
```
