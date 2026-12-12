# 69_flash_xip_perf

What the XIP cache does for code and data in flash. Once a second the cache's hit and
access counters are read around a table walk, and 4 KB of a `constexpr` table in flash is
copied out by the CPU (through the cache) and by the XIP streaming FIFO into a DMA channel
(around it), with both times in the log and both copies checked against the table the
compiler built. pico-examples' `flash/cache_perfctr` and
`flash/xip_stream`.

## What it shows

- **`Kvasir::Xip::counters()`, `resetCounters()`** (`chip/rp_common/Xip.hpp`, new for this
  example): `CTR_HIT` and `CTR_ACC`, the cache's own statistics, as a hit rate over any
  stretch of code.
- **`Kvasir::Xip::stream<Dma, channel>(flashAddress, into, words, callback)`**: the cache
  controller fetches a run of words in the background into its FIFO; the DMA channel,
  paced by the `xip_stream` request, drains it through the auxiliary window so the core's
  own fetches are not disturbed and the cache is not polluted.
- **Reading the numbers, measured**: the same walk runs twice, once over the whole table
  (as big as the 16 KB cache, so it keeps missing; `sizeof(Table) == CacheBytes` is a
  `static_assert`) and once over a 1 KB slice of it, which is cached after its first pass
  and runs at nearly 100 % hits; both hit rates are in the log. The copy is one flash
  sector (`Kvasir::Flash::SectorSize`), and the stream is waited for with a deadline. A
  build whose table is not in the XIP window streams nothing and says so.
- **The stream's source is the table itself**: its flash address comes from the object,
  not from a literal, and what the DMA brought back is compared with a compile-time truth.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
69_flash_xip_perf: XIP cache counters and the streaming FIFO; 16384 byte table at 0x10004000
since boot: 20512 hits of 24880 accesses (82.4 %)
work() over 16384 bytes: 410us, 1120 hits of 4230 accesses (26.4 %), result 0x...
work() over 1024 bytes: 180us, 4190 hits of 4230 accesses (99.0 %), result 0x...
4096 bytes from flash: memcpy 48us (identical), XIP stream + DMA 41us (identical)
```
