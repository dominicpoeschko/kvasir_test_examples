# 95_crc_engine

The SDK's one CRC template, `Kvasir::Crc::Engine` (`Kvasir_SDK/src/kvasir/Util/Crc.hpp`), on the board:
every preset's check value, what each table size costs and gains, the RP DMA sniffer against the software
for every CRC the sniffer can compute, the incremental and resumed forms, and the buffer size from which
the sniffer is the faster of the two. It judges itself: one line per check, then `CRC|DONE|ok=..|fail=..`.

## What it shows

- **A CRC as its parameters.** `Kvasir::Crc::Params<T>{width, poly, init, refin, refout, xorout, check}`
  (the Rocksoft model) with the catalogue's check value - the CRC of `"123456789"` - as part of it; the
  engine asserts it at the first `finish()`, so a wrong parameter set does not compile. Thirteen named
  presets (`Presets::crc32IsoHdlc`, `crc16Ibm3740`, `crc8MaximDow`, `crc7Mmc`, ...) and aliases
  (`Crc32`, `Crc16Ccitt<>`, `Crc8Sensirion<>`, ...).
- **The table size as a template argument.** `Engine<P, 0>` bitwise, 4, 16 or 256 entries; the same CRC
  at every size. Defaults: bitwise for 8-bit and smaller CRCs, 16 entries for 16/32-bit ones (64 bytes for
  CRC-32). The speed lines below are the measured cost.
- **The sniffer behind the same shape.** `Kvasir::DmaCrc::SnifferCalc<P, Dma, channel>`
  (`chip/rp_common/DmaCrc.hpp`) maps the parameters to SNIFF_CTRL at compile time
  (`Kvasir::DmaCrc::sniffFor<P>()`) and has `type` + `calc(span)` like `Kvasir::Crc::Calc<Engine>`; a CRC the
  sniffer cannot do (CRC-8, CRC-32C, another seed) does not compile. The reflected CRC-16s (KERMIT, X-25)
  are in the upper half of SNIFF_DATA - OUT_REV reverses all 32 bits - which `sniffResult()` takes care of.
  `calc()` is `SnifferEngine<P, Dma, channel>::compute`: the word-aligned middle of a buffer in word transfers
  (where that pays for the extra transfers of an unaligned head and tail: 128 bytes of words each), the rest
  in byte transfers, one arm of the sniffer for all of them.
- **The image's CRC engine.** `SnifferChannel` is `Kvasir::DmaCrc::Sniffer<Dma, ch0>`, named in the hook
  `Kvasir::Crc::ImageEngines<Tag::User>` (`using type = SnifferChannel;`). Every library that takes
  `Kvasir::Crc::ImageEngine<P>` - CellStore's cells, SdCard's blocks, a packager through
  `Crc::Calc<ImageEngine<P>>` - then runs on the sniffer for the seven CRCs it computes and on the software
  for the rest; in a constant expression `ImageEngine<P>::compute` is always the software (a `static_assert`
  over the check input here). `CRC|IMAGE|...`: for all 13 presets, the image's engine against
  `Engine<P>` over one span at offsets 0..3 and sizes 0..70 plus 12 longer sizes around the word threshold, and
  over the whole buffer in pieces (a 12-byte header, then 1..300 bytes) - 336 cases a preset.
- **The sniffer's channel and the sniffer are reserved at compile time.** The `Sniffer` entry (and a listed
  `SnifferCalc`) has `Claims` (its DMA channel), so listing it in the Startup list makes Startup refuse a driver
  on the same channel ("a hardware resource is claimed by two peripherals ... DMA channel 0") and a `Dma` that is
  in no list ("claims a hardware resource nothing in any Startup list provides"). It costs no code. One entry
  per channel: every CRC here shares channel 0, and a second entry on it would be a second claimer. It also
  provides the sniffer, "per call"; an `ImageCheck::RpStream` (listed itself or through its `Checker`) provides it
  "held", because its pass keeps the sum in SNIFF_DATA across turns, and the two collide: built with
  `-DEXAMPLE95_SNIFFER_CONFLICT`, which lists an `RpStream` on channel 1 beside them, the example does not compile
  ("a hardware resource is provided by two peripherals ... DMA CRC sniffer"). Not listed, nothing is checked.
- **Pieces and resume.** `update()` over any split and `resume(previous)` (zlib's `crc32(previous, data)`)
  give the one-pass result.
- **zlib's `crc32(previous, piece)` on the sniffer.** `SnifferChannel::Crc32Chain::crc32` is the shape a store
  that chains its CRC over pieces takes (fs::log's `StoreDefaults::Crc`): `previous` 0 arms the sniffer, a
  `previous` the sniffer still holds (this setting on this channel, SNIFF_DATA reading as `previous`) goes on in
  it, anything else goes on in the software from `previous` - the sniffer is never seeded with an undocumented
  value. `CRC|CHAIN|...`: the buffer in 1..300-byte pieces, the same with another sniffer user between two pieces,
  and from a `previous` out of storage - all three the one-pass CRC. The chain runs only on the set the hook names,
  which the Startup list then claims: built with `-DEXAMPLE95_CHAIN_UNCLAIMED`, which takes the chain of a `Sniffer`
  on channel 1, the example does not compile ("Kvasir::DmaCrc::Crc32Chain runs on the image's CRC engine set ...").
- **The sniffed transfers write a static word of their channel** (`Kvasir::DmaCrc::Detail::sniffSink<Dma, ch>`), not a
  word of the caller's stack, so a channel that does not come to rest after an abort goes on writing into a word of its
  own: a byte sniff of "123456789" leaves '9' (0x39) in its low byte - SRAM takes the addressed byte lane of the DMA's
  replicated byte (RP2040 datasheet 2.5.1.1, RP2350 12.6.2.1). `CRC|SINK|...` (the word written 0 before, read after).
- **A transfer that fails is said, never a CRC.** Every sniffed transfer is waited for with a bound (10 ms for at
  most 4096 transfers, OnTimeout::Report). A bus error: the engine over 8 bytes of SIO, which the DMA cannot see
  ("only accessed by the processors", RP2040 datasheet 2.3.1; "not visible from the DMA bus ports", RP2350
  12.6.7) - `ImageEngine::failed()` after `update()`, `sniff<>()` returns `Failure::busError`, the error flags are
  cleared and the next CRC on the channel is right. A channel that never finishes: channel 1, paced by DMA timer 0
  at one transfer per 256 clk_sys, writes 0 into channel 0's AL1_CTRL again and again for ~8000 cycles, so one lands
  inside the sniffer's 4 KiB transfer wherever its start falls - EN clear pauses it with BUSY high; the wait gives up
  and aborts the channel: `sniff<>()` returns `Failure::timeout`, and `SnifferEngine::compute` returns the software's
  CRC instead (it has no way to say it failed). Each failure is counted in `Kvasir::DmaCrc::failures()`.
  `CRC|FAIL|bus error|...`, `CRC|FAIL|stuck channel|...`. (The other half of the contract - a second user arming the
  sniffer while one holds it panics where debug checks are on - is chip_rp_common's host test `dma_crc_hold_test`:
  it would end this run.)
- **The break-even between the software and the sniffer.** CRC-32/ISO-HDLC and CRC-16/IBM-3740 over 1, 2,
  4 ... 4096 bytes, from RAM and from the same bytes in flash (`.rodata`, read through the XIP cache), in
  core cycles: DWT_CYCCNT on the M33, the SysTick clock on the M0+ (the Armv6-M DWT has no cycle counter).
  Each number is the median of 3 back-to-back runs minus the two counter reads (2 cycles on the M33, 60 for
  the SysTick clock). Columns: the software at table sizes 0, 16 (the default) and 256, each called through
  a `noinline` function; `hw8` = `DmaCrc::sniff<>()` (byte transfers: arm,
  start, spin on BUSY, read; the DmaBase's completion interrupt runs inside the window); `hw32` = the same
  with word transfers (whole words only, 0 below 4 bytes). Pointer and size pass through an empty `asm`,
  so no CRC over the constexpr flash bytes is folded at compile time. Every column must give the same CRC,
  else the line says MISMATCH and a warning lists the values. `CRCBE|BREAK|...` names the first size from
  which each sniffer form stays faster than each table size.
- **Word transfers need no SNIFF_CTRL.BSWAP, in any mode**: the sniffer takes a word's bytes in memory
  order for the reflected and the unreflected CRCs, CRC-16 as CRC-32 (with BSWAP, CRC-16/IBM-3740 and
  CRC-32/BZIP2 came out wrong; measured on both chips).
- A 200 ms pause before the break-even lets the printer read the earlier lines first: while it still read
  them over SWD, the first CRC-32 software timings were up to 5 % slower and spread as much between runs.
- The timing loop writes each result to a `volatile` with a compiler barrier between passes: without
  them the optimiser merges the passes or drops them (0 µs). And the main loop after `DONE` blinks the
  LED: a loop with nothing but `StackProtector::turn()` in it has no side effect while the stack is
  intact, and the release build took that as a loop that must end - through the handler's assert.

## Wiring

None.

## Expected log

`95_crc_engine_sanitize` judges (then `kvasir_bench.py ub` = 0); the speed numbers are from
`95_crc_engine_release_log`. Measured 2026-10-22 (step 132e): ok=113, fail=0, 0 UB on the Feather and on the Pico (the
`CRC|CHAIN`, `CRC|SINK` and `CRC|FAIL` lines; ok=112 on the Feather before `CRC|SINK`, ok=103 on both boards before the
chain and the failures); the speed and break-even numbers from the run before the `CRC|IMAGE` section, ok=90:

```
95_crc_engine: Kvasir::Crc::Engine, 4096 B buffer, the sniffer on DMA channel 0
CRC|CHECK|CRC-8/SMBUS|0xf4|ok                                   (13 lines, one a preset)
CRC|SPEED|CRC-32/ISO-HDLC|table=0|bytes=0|7322µs for 16384 B|cyc/B=67.0|crc=0x1d741aea|ok
...                                                             (4 table sizes x 3 CRCs)
CRC|HW|CRC-16/X-25|9 B|sw=0x906e|hw=0x906e|ok                   (7 presets x 2 inputs)
CRC|PIECES|CRC-32/ISO-HDLC|whole=0x1d741aea|pieces=0x1d741aea|resumed=0x1d741aea|ok
CRC|IMAGE|CRC-8/SMBUS|software|cases=336|mismatch=0|ok          (13 lines, one a preset)
CRC|IMAGE|CRC-32/ISO-HDLC|sniffer|cases=336|mismatch=0|ok
CRC|CHAIN|whole=0x1d741aea|pieces=0x1d741aea|interleaved=0x1d741aea|stored=0x1d741aea|ok
CRC|SINK|sniffSink after a byte sniff of "123456789" 0x00000039 (low byte '9' = 0x39)|crc 0xcbf43926|ok
CRC|FAIL|bus error|engine failed=true|sniff=busError|bus errors 2|then 0xcbf43926|ok
CRC|FAIL|stuck channel|sniff=timeout|compute=0x1d741aea (software 0x1d741aea)|then 0x1d741aea|timeouts 2|ok
CRCBE|DWT_CYCCNT|median of 3|measurement overhead 2 cycles taken off|ram at 0x200786d0, flash at 0x1000....
CRCBE|CRC-32/ISO-HDLC|ram|1 B|sw0=102|sw16=99|sw256=38|hw8=75|hw32=0|jitter=568|crc=0xb669474d|ok
...                                                             (12 sizes x 2 CRCs x ram/flash)
CRCBE|BREAK|CRC-32/ISO-HDLC|ram|hw8 from: sw0 1 B, sw16 1 B, sw256 8 B|hw32 from: sw0 4 B, sw16 4 B, sw256 8 B
CRC|DONE|ok=113|fail=0
```

The stuck-channel line comes ~110 ms after the one before it on the Feather: two waits that run to their bound (10 ms
at the chip's ceiling clock; the core runs slower, so the real time is longer).

Cycles per byte, release_log (the table bytes are entries x value size; in brackets the 2026-10-03 number
where it differs by more than 1):

| CRC | table | bytes | Feather RP2350 (M33, 150 MHz) | Pico RP2040 (M0+, 125 MHz) |
|---|---|---|---|---|
| CRC-32/ISO-HDLC | 0 | 0 | 67 (70) | 92 (94) |
| | 4 | 16 | 46 | 58 |
| | 16 | 64 | **41 (28)** | **52 (36)** |
| | 256 | 1024 | 10.5 (14.5) | 15.8 |
| CRC-16/XMODEM | 0 | 0 | 78 | 103 |
| | 4 | 8 | 51 | 63 |
| | 16 | 32 | 30 | 37 |
| | 256 | 512 | 14.2 | 16.4 |
| CRC-8/NRSC-5 | 0 | 0 | 79 (81) | 106 (111) |
| | 4 | 4 | 54 | 58 |
| | 16 | 16 | 34 | 36 |
| | 256 | 256 | 10.6 | 12.2 |

The default CRC-32 engine (`Crc32`, 16 entries) is ~45 % slower than on 2026-10-03 on both chips while the
CRC-16 one is not; not bisected.

The break-even, CRC-32/ISO-HDLC from RAM, core cycles (median of 3 runs of the board, each the median of 3):

| bytes | F sw16 | F sw256 | F hw8 | F hw32 | P sw16 | P sw256 | P hw8 | P hw32 |
|---|---|---|---|---|---|---|---|---|
| 1 | 99 | 38 | 75 | - | 123 | 60 | 98 | - |
| 4 | 222 | 68 | 80 | 73 | 279 | 105 | 102 | 87 |
| 8 | 386 | 108 | 86 | 74 | 487 | 165 | 107 | 86 |
| 64 | 2682 | 668 | 155 | 93 | 3399 | 1005 | 177 | 106 |
| 256 | 10554 | 2588 | 395 | 153 | 13383 | 3885 | 417 | 166 |
| 1024 | 42042 | 10268 | 1355 | 393 | 54180 | 15657 | 1377 | 406 |
| 4096 | 167996 | 40988 | 5195 | 1353 | 215336 | 62090 | 5218 | 1366 |

The sniffer costs ~75 (M33) / ~97 (M0+) cycles fixed plus 1.25 cycles per byte from RAM (~1.6-1.8 from
flash); with word transfers ~73 / ~85 plus 0.31 per byte (0.38-0.44 from flash). It is faster than the
default software engine from 1 byte on both chips, for CRC-32 and CRC-16, from RAM and from flash; against
the 256-entry table from 6 bytes (Feather) and 4 bytes (Pico) with byte transfers (CRC-16: 7 / 5), from 8 /
4 bytes with word transfers (whole words; interpolated 4.5 / below 4). Every size gave the same CRC in every column on both boards. The full
tables: kvasir_work `plans/refactor_analysis/goal_audit/steps/134b_measure.md`.
