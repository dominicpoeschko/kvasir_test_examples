# 138_pio_dma_all_instances

DMA paced by each PIO instance's own data requests, on all three PIOs of the RP2350. State machine 0 of PIO0, PIO1
and PIO2 runs the same three-instruction loopback (`pull`, `mov isr, osr`, `push`, divider 4). For each instance a TX
DMA channel paced by the machine's TX DREQ feeds it 256 words, and an RX channel paced by its RX DREQ drains them into
a second buffer. Every second the two buffers of each instance are compared and one `PIODMA|CHECK` line per instance
is logged, then `PIODMA|DONE|ok=..|failed=..`. RP2350 only (`RP2350_ONLY`): the RP2040 has no PIO2.

## What it shows

- **`StateMachine::txDmaTrigger<Dma>()` / `rxDmaTrigger<Dma>()`** (`chip/rp_common/PioStateMachine.hpp`, from
  the PIO rows of the chip's block table, `Rp::Block<PIO::Registers<n>>::dreqTxOf<m>()` / `dreqRxOf<m>()`) for every instance: DREQ `PIOn_TXm` = 8n + m,
  `PIOn_RXm` = 8n + 4 + m (RP2350 datasheet 12.6.4.1, Table 1254; RP2040 datasheet 2.5.3.1, Table 120). A
  `static_assert` in `PioStateMachine.hpp` ties every name to that arithmetic, and the example's own `static_assert`s
  show PIO2's (16 and 20). Before this example's change every instance other than 0 got PIO1's DREQs, so a PIO2
  machine fed by DMA (ws2812, PioQspi, I2sOut) was paced by PIO1's FIFOs.
- **A state machine with no pins**: a config without `setPins` / `outPins` / `inPins`; the program only moves words
  between the FIFOs.
- **PIO2 as a Startup-list peripheral** like PIO0 and PIO1: reset release, program load, start.
- **Self-judging and self-recovering**: a mismatch, or a transfer not finished within 10 ms, is a `FAIL` line with
  the instance, the words each channel had left and the first bad index. Both channels are then aborted
  (`Dma::abort<Tx, Rx>()`), the machine's FIFOs emptied and the machine restarted, and the next round tries again.
  A word carries its instance, round and index, so a word from another instance or an earlier round never matches.

What a wrong DREQ does on silicon (checked once with a copy of this example whose PIO2 channels were paced by PIO1's
DREQs, as the old mapping did): PIO2's TX channel moves 4 words - the credit of PIO1's empty 4-deep TX FIFO
(credit-based DREQs, RP2350 datasheet 12.6.4.2) - and stalls; the RX channel moves none. Every round:
`PIODMA|CHECK|pio2 loopback|timeout after 10001µs: tx 252 rx 256 words left, first bad index 0|FAIL`, PIO0 and PIO1
stay ok, 0 sanitizer reports.

## Wiring

None.

## Expected log

Feather RP2350, `138_pio_dma_all_instances_sanitize` (`kvasir_bench.py ub` = 0); `_release_log` prints the same:

```
boot: test_examples(...) reset cause: por
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
138_pio_dma_all_instances: 256 words through SM0 of PIO0, PIO1 and PIO2, DMA paced by each instance's own DREQs, every 1s
PIODMA|CHECK|pio0 loopback|256/256 words in 21µs|dreq tx 0 rx 4|ok
PIODMA|CHECK|pio1 loopback|256/256 words in 20µs|dreq tx 8 rx 12|ok
PIODMA|CHECK|pio2 loopback|256/256 words in 21µs|dreq tx 16 rx 20|ok
PIODMA|DONE|ok=3|failed=0
...
PIODMA|DONE|ok=120|failed=0
```

and no `FAIL` line. Run on the Feather: sanitize 120 of 120 checks in 40 rounds, release_log 99 of 99 in 33 rounds,
0 sanitizer reports. Wait for a round with `kvasir_bench.py wait-for <build> 138_pio_dma_all_instances_sanitize
'PIODMA\|DONE'` (the pipe escaped: the pattern is a regex).
