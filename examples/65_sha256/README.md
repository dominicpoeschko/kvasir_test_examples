# 65_sha256

The RP2350's SHA-256 accelerator. At boot two FIPS 180-4 test vectors are hashed and
checked; then once a second the first 64 KB of the firmware image is hashed by the CPU
feeding the block and again by a DMA channel, and the two digests and times are logged.
pico-examples' `sha/sha256`.

## What it shows

- **`Kvasir::Sha256::Sha256<>`** (`chip/rp_common/Sha256.hpp`), new for this example: the
  block as a Startup-list peripheral. It does the compression, not the padding, so the
  driver keeps the partial block and appends the 0x80, the zeros and the bit length in
  `finish()`; `start()` / `update()` / `finish()`, or `hash()` in one call. Byte swapping
  is on, so a byte stream from memory hashes as a byte stream.
- **`updateDma<Dma, channel>(bytes, callback)`**: whole 64-byte blocks through a DMA
  channel paced by the block's request line (the `sha256` TREQ), the tail by the CPU,
  then `finish()`.
- **What it is for**: a firmware self-check of 64 KB takes a few milliseconds, and by DMA
  the CPU is free while it runs. The image is read from `Kvasir::Flash::XipBase`.
- **The known digests** are parsed from hex by a `consteval` function into an
  `std::optional`, and a `static_assert` names the vector whose parse failed: a typo in a
  test vector is a build error, not a "WRONG" in the log. The DMA completion is waited
  for with a deadline; a stuck channel is a warning, not a hang. The first word of a digest is
  `std::byteswap(std::bit_cast<std::array<std::uint32_t, 8>>(d)[0])`, asserted against the
  vectors at compile time.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
65_sha256: the SHA-256 block, FIPS vectors then 64 KB of the image by CPU and by DMA
"abc": 0xba7816bf... correct; 56-byte vector: 0x248d6a61... correct
64 KB: CPU 2400us, DMA 2300us, digest 0x3e5a...  same both ways
```
