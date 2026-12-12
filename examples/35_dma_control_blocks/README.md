# 35_dma_control_blocks

A chain of DMA transfers with no CPU in between: a control channel reprograms a data
channel from a table of {count, address} blocks, the data channel feeds each block to the
UART's TX FIFO and chains back to the control channel for the next one, and a null block
at the end raises the interrupt. With TX jumpered to RX the text comes back through the
UART driver and is logged. pico-examples' `dma/control_blocks`.

## What it shows

- **`Kvasir::DMA::ChannelConfig`** (`chip/rp_common/DMA.hpp`), new for this example: a
  channel's whole CTRL register as one structural value (trigger, transfer size, the
  increments, `chainTo`, `irqQuiet`, an address ring, byte swap, the sniffer).
  `Dma::configure<Ch, Cfg>(dest, source, count, callback)` programs a channel without
  starting it, `Dma::trigger<Ch...>()` starts several at once, and
  `Dma::controlWord<Ch, Cfg>()` is a compile-time constant for tables of your own.
- **`Dma::startControlBlocks<Ctrl, Data, DataCfg>(dest, blocks, callback)`**: the control
  channel writes two words per block into the data channel's AL3 alias (TRANS_COUNT, then
  READ_ADDR_TRIG, which starts it), with an eight-byte ring on its write address so it
  writes the same two registers each time. The data channel's `chain_to` points back.
- **`irq_quiet`**: with it the data channel's interrupt is the null trigger at the end of
  the chain, not every block's completion.
- **`Kvasir::DMA::ControlBlock`**: `of(span)` and `end()`, filled from a `constexpr` word
  table with `std::ranges::transform`; the block count, the byte total and the time on the
  wire (`WireTime`, from the baud rate) follow from the table, and a `static_assert` keeps
  the wire time under the chain wait.

## Wiring

A jumper from the UART's TX to its RX (GPIO0 to GPIO1) to see the text come back;
without it the chain still runs and reports its timing.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
35_dma_control_blocks: 6 blocks, 35 bytes (3039us on the wire), data channel 1 <- control channel 2 -> UART0 TX
data channel CTRL word 0x00a04029
round 1: chain done in 3100us, received 35 bytes: Transferring one block at a time.
```
