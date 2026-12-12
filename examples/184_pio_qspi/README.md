# 184_pio_qspi

The QSPI transport for DCS panel controllers (chip_rp_common `pio/PioQspi.hpp`, `Kvasir::Display::PioQspi`: CO5300,
ST77916, ST77922) on a bare board, judged by the chip itself. Its only user so far is defender_display's AMOLED; here
no panel is fitted. A PIO machine on the other block samples the six pins on every rising clock edge (the edge a panel
samples on) and a DMA channel puts the samples into RAM; a machine on the transport's own block plays the panel's part
of a register read on D0. Every second one round of checks, one `QSPI|CHECK` line each, then
`QSPI|DONE|ok=..|fail=..` (counts since boot). Both RP chips.

## What it shows

- **`PioQspi<Clock, Dma, channel, priority, Config>`**: one PIO state machine (`QspiPanelProgram`, three entry
  points at offset 0) and one DMA channel; the chip select is a plain GPIO the transport drives. The framing of a DCS
  panel (CO5300 datasheet 5.2.1, md l.757): the instruction byte, the 24-bit address {00h, command, 00h}, then
  single-lane parameters (instruction 02h) or the pixels on four lanes (32h). Every bit MSB first, every nibble high
  first with its MSB on D3. Every sampled edge has CS low.
- **`writeCommand(cmd, params)`** (synchronous, at most four parameters): `02 00 2A 00 00 10 01 C5`, 64 edges on D0.
- **`writePixels(data)`** (asynchronous: `turn()` until `idle()`, the span stays valid meanwhile): `32 00 2C 00` on D0,
  then 16 bytes as 32 nibbles on D0..D3.
- **`fillPixels(high, low, n, continuation)`**: `32 00 3C 00` (RAMWRC, continued), then `F 8 1 F` for each of eight
  pixels - one 16-bit word the DMA rereads.
- **`readRegister(instruction, command, dummyBytes, out)`**: the header `0B 00 04 00` (the Sitronix form, one dummy
  byte), then 32 read edges with the four lanes released (`set pindirs, 0`). The responder drives D0 from the second
  read edge on - seven bits of the dummy byte, then `5A C3 81` - and `out` holds `5A C3 81`. **The release is
  seen**: `main()` gives D1..D3 pull-ups (PADS_BANK0 `PUE`, RP2040 datasheet Table 346, md l.16859; RP2350 Table 885,
  md l.41279; the transport leaves its pads without a pull), so released they read high on the read's last 16 edges;
  still driven they would hold the header's 0 (an `OUT` writes zeroes past its bit count, RP2040 datasheet 3.4.5.2,
  md l.18361). The pixel write after the read shows the lanes are outputs again (with the pull-ups, a lane left
  released would read 1 there).
- **`readBaudRate`**: a 64-byte read (one dummy byte: 552 clock periods, the header included) takes what
  `readBaudRate` says, at most 2 % + 20 us more (the responder is not armed for it: D0 floats). At the write clock it
  would take half as long.
- **The bus rate**: a 4096-pixel fill (header + 16 384 clock periods) takes what `baudRate` says, at most 2 % + 20 us
  more.
- **`failed()` / `link()` / `clearError()`**: a payload whose state machine is stopped under it (`Qspi::Sm::
  setEnabled(false)` right after `fillPixels`) fails after `Config::timeout` (20 ms here, 250 ms by default): the DMA
  aborted, CS released, `link()` = `absent` until `clearError()`. The transport has no lever of its own, by design:
  `Display::DcsPanel`'s retry clears it. **The next frame is right again** - the check that found a bug (below).
- **A sampler on another PIO block**: `foreignPads` for six pads the transport owns - "the input is always connected"
  (RP2350 datasheet 9.4, Table 678, md l.32846; RP2040 2.19.2, md l.13285); `wait 0 pin` / `wait 1 pin` / `in pins, 6`, autopush at 6, a DMA channel
  paced by its RX DREQ.
- **A responder on the transport's block**: a pad carries one PIO block's function, so only a machine of that block
  can drive D0. Listed as an output, D0 would get a second pin action (two providers of one pad), so the responder
  lists the pads as `foreignPads` inputs and `main()` points its SET/OUT mapping at D0 (one `PINCTRL` write through the
  field API). The PIO keeps the last level and direction any machine of the block wrote to a pin (RP2040 datasheet
  3.5.6.1, md l.19222; RP2350 11.5.6.1, md l.47891): the responder takes D0 after the transport released it, and the transport's
  `set pindirs, 0b1111` after the read takes it back.

### The bug the example found (fixed 2026-10-21)

After the stalled payload the first command came out with **one byte too many**: 72 edges, a stale `00` ahead of
`02 00 2A ...` (the sampler showed it: the eight edges past the expected 64 were the last parameter, `C5`). The aborted
payload had left words in the TX FIFO, and `sendHeader()` restarted the machine (SM_RESTART + a forced `jmp` through
SMx_INSTR) *before* it emptied the FIFOs. With autopull on, every non-OUT cycle - the forced `jmp` too - refills an
exhausted OSR from a non-empty FIFO (RP2040 datasheet 3.5.4.2, md l.19080; RP2350 11.5.4.2, md l.47759), so the OSR
held a stale word when the frame started. `enterPhase()` empties the FIFOs between the stop and the restart now. On a
panel the first command after a failure (DcsPanel's retry) was garbled.

### What it does not check

The panel side: no CO5300 timing (TSCYC, TSOD), no `Display::DcsPanel` bring-up on top, and the clock runs at
clk_sys / 16 instead of a panel's 37.5..50 MHz (the sampler needs eight cycles a clock phase; the framing code is the
same at every rate). `primaryPrepare()` (the SecondaryCore rendezvous hook) is not called. A read's header is not
timed apart from its payload: at the write clock it would make the 64-byte read about 3 us shorter, inside the
call's own few microseconds. D0's release is not seen (the responder drives it), only D1..D3's.

## Wiring

None. GPIO10..15 (Feather D10..D13 and two HSTX-only pins; Pico GPIO10..15) are driven: wire nothing else to them.
D0..D3 = GPIO10..13, SCK = GPIO14, CS = GPIO15.

## Expected log

`184_pio_qspi_sanitize`, 2026-10-21, with the release and read-rate checks: Feather RP2350, `kvasir_bench.py ub` = 0,
every round the same (the first one here):

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
184_pio_qspi: PioQspi on PIO0 SM0, D0..D3 GPIO10..13, SCK GPIO14, CS GPIO15; write 9375000 Hz, read 5000000 Hz; sampler PIO1 SM0, responder PIO0 SM1
QSPI|CHECK|writeCommand(2Ah, 4 params): 02h 00h 2Ah 00h + params on D0, every edge inside CS|ok
QSPI|CHECK|writePixels(16 bytes): 32h 00h 2Ch 00h on D0, then the bytes on D0..D3, high nibble first|ok
QSPI|CHECK|fillPixels(0xF8, 0x1F, 8, continuation): 32h 00h 3Ch 00h, then F 8 1 F per pixel|ok
QSPI|read 0Bh 04h, one dummy byte: 0x5a 0xc3 0x81
QSPI|CHECK|readRegister(0Bh, 04h, 1 dummy): the header, 32 read edges, D0 driven by the responder|ok
QSPI|CHECK|readRegister released the lanes: D1..D3 float up to their pull-ups|ok
QSPI|CHECK|readRegister returned the reply after the dummy byte: 5A C3 81|ok
QSPI|CHECK|writePixels after the read: the four lanes drive again|ok
QSPI|a 64-byte read at 5000000 Hz: 116 us, 110 us expected
QSPI|CHECK|a 64-byte readRegister takes what readBaudRate says (at most 2 % + 20 us more)|ok
QSPI|4096 pixels at 9375000 Hz: 1758 us, 1751 us expected
QSPI|CHECK|a 4096-pixel fill takes what baudRate says (at most 2 % + 20 us more)|ok
QSPI|stalled payload: failed after 20ms
QSPI|CHECK|a stalled payload fails after Config::timeout (20 ms)|ok
QSPI|CHECK|failed: link() absent, the chip select released|ok
QSPI|CHECK|clearError(): idle, link() answering|ok
QSPI|CHECK|writeCommand after clearError(): the next frame is right|ok
QSPI|CHECK|between frames: link() answering, CS high|ok
QSPI|DONE|ok=14|fail=0
```

82 rounds, `ok=1148|fail=0` (14 a round); the 64-byte read 113..116 us, the fill 1757..1759 us. Before those two
checks (12 a round; the fill then 1753..1756 us): Feather 26 rounds `ok=312`, Pico 25 rounds `ok=300`, both `fail=0`;
the Pico: `write 7812500 Hz`, the fill `2109..2110 us, 2101 us expected`, the rest the same. **The Pico run of the two
added checks is owed** (the Pico did not answer its probe that evening: `Failed to power up DAP`). Before the FIFO fix
the Feather logged, once a round:

```
QSPI|command: 64 edges sampled and more, expected 64
QSPI|CHECK|writeCommand after clearError(): the next frame is right|FAIL
```
