# 12_dma_memcpy

A 16 KB memory-to-memory DMA transfer with a completion callback, timed against
`std::ranges::copy`.

## What it shows

- **`Kvasir::DMA::DmaBase<Config>`.** The controller as a Startup-list entry: it owns
  channels (`numberOfChannels`, or an explicit `channels` set) and a DMA interrupt line, and
  runs the completion callbacks from that interrupt. `callbackFunctionSize` is the capture
  storage per channel.
- **`Dma::start<channel, ChannelConfig>(std::span dest, std::span source, callback)`.** One
  descriptor, `Kvasir::DMA::ChannelConfig{.priority, .trigger, .size, .incrementRead,
  .incrementWrite, ...}`, for every transfer (`retrigger<>`, `configure<>` and control blocks
  take the same one; chaining, rings, the sniffer and byte swap are its other fields, off by
  default). The count is the source's size, the element width is checked against `.size` at
  compile time, and no address is cast by hand. It returns a
  `[[nodiscard]] bool`: false when the destination is too small, and nothing was started.
  `TriggerSource::permanent` means "as fast as the bus allows"; a peripheral trigger
  (`uart0_tx`, `spi0_rx`, `adc`, `pio0_tx0` ...) is how the UART, SPI, ADC and WS2812
  drivers pace their transfers. 32-bit words, both addresses incrementing.
- **A bounded wait.** The loop waits for the callback under a 10 ms deadline; a transfer
  that never completes is logged as `TIMED OUT` and the channel aborted, not a hung loop.
- **`Dma::ready<channel>()`** to poll instead of a callback, **`Dma::abort<channel>()`** to
  stop a transfer and leave the channel restartable.
- **Abort in flight, checked.** Once a round the transfer is aborted right after its start,
  100 times, each followed by a full transfer. `abort<Cs...>()` (one or several channels at
  once) clears the interrupt enable, waits for `CTRL.BUSY` as well as `CHAN_ABORT`, drops the
  flag a late in-flight write raises (RP2040-E13) and keeps the channel from re-triggering
  itself (RP2350-E5). The check: one completion per restarted transfer, none while the
  channel is still busy (that would be the aborted transfer's), and the copy intact.
- **What it costs.** The DMA moves a word per bus cycle; the CPU loop is not far behind on
  a memcpy, but the DMA does it while the CPU does something else. The DMA time logged is
  from the `start()` call to the callback, what the transfer costs the CPU that asked for
  it; the CPU time is the copy alone.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
12_dma_memcpy: 16384 bytes by DMA channel 0 vs. std::ranges::copy, every 1s
round 1: DMA 112us from start() to the callback (verified), std::ranges::copy 138us (verified)
round 1: 100 aborts in flight: 100 completions for 100 restarts, 0 early, 0 undrained, 0 corrupt, clean
```

The LED is on during each round.
