# 65_sha256

The RP2350's SHA-256 accelerator. At boot two FIPS 180-4 test vectors are hashed and
checked, and the block is shown to have one user at a time; then once a second the first
64 KB of the firmware image is hashed in software, by the CPU feeding the block and again
by a DMA channel, and the digest and the three times are logged. pico-examples'
`sha/sha256`.

## What it shows

- **`Kvasir::Sha256::Sha256<>`** (`chip/rp_common/Sha256.hpp`): the block as a
  Startup-list peripheral, and its **`Engine`**: `start()` / `update()` / `finish()`, or
  `hash()` in one call. The block does the compression, not the padding, so the engine
  keeps the partial block and appends the 0x80, the zeros and the bit length in
  `finish()`. Whole blocks go to the hardware from where they lie, a word at a time. Byte
  swapping is on, so a byte stream from memory hashes as a byte stream.
- **One user at a time**: there is one block with one state, and the boot ROM hashes on it
  too. An engine holds boot lock 0 from `start()` to `finish()`. A second engine started
  meanwhile has no digest (`finish()` is a `std::optional`),
  `Bootrom::getPartitionTableInfo()` answers `Bootrom::lockRequired` without calling the
  boot ROM, and the first engine's digest is right all the same.
- **`Engine::updateDma<Dma, channel>(bytes, callback)`**: whole 64-byte blocks through a DMA
  channel paced by the block's request line (the `sha256` TREQ), the tail by the CPU,
  then `finish()`. A DMA starts on a block boundary only (RP2350 datasheet 12.13.4): behind
  64 bytes the CPU took the rest goes by DMA, with a partial block waiting the CPU takes the
  data, and the digest is the same.
- **`Engine::abortDma<Dma, channel>()`**: the way out when the callback does not come within
  the deadline. The channel is stopped, `finish()` has no digest and gives the block back;
  without it the engine would keep boot lock 0 and nobody would hash again. An engine used or
  ended while its DMA still runs is a failed check (`KVASIR_CHECK`).
- **`Kvasir::Picobin::HashEngine`** (`chip/PicobinReader.hpp`), the concept that
  `Picobin::Sha256` (software, constexpr) and `Sha::Engine` both satisfy: one function
  template hashes the image with either. [199_tbyb_ab_update](../199_tbyb_ab_update) seals
  and walks an image with them.
- **What it is for**: a firmware self-check of 64 KB takes a few milliseconds, and by DMA
  the CPU is free while it runs. The image is read from `Kvasir::Flash::xipBase`.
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
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
65_sha256: the SHA-256 block, FIPS vectors then 64 KB of the image in software, by CPU and by DMA
"abc": 0xba7816bf... correct; 56-byte vector: 0x248d6a61... correct
one user at a time: a second engine has no digest ok, the boot ROM is not called ok, the first digest is right ok, the boot ROM answers again ok
updateDma behind 4 bytes: by the CPU, in time ok, the digest ok
updateDma behind 64 bytes: by the DMA, in time ok, the digest ok
updateDma given up: the channel stopped ok, no digest ok, the next hash is right ok
64 KB: software 91782µs, CPU 8562µs, DMA 2809µs, digest 0x5c118e77... the same all three ways
```

The digest is the image's own. The times are a `sanitize` build's; its checks cost the software and the CPU way most.
An earlier form of the example took 2400 us by the CPU (a byte at a time into a buffer, a poll per word) and 2300 us by
the DMA.
