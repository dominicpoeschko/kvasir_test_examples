# 24_adc_dma_capture

The ADC free-running at 100 kS/s into DMA ping-pong buffers. Every full buffer is reduced
to minimum, maximum, mean and RMS in the DMA interrupt; the loop reports them.
pico-examples' `dma_capture` and `microphone_adc`.

## What it shows

- **`Kvasir::ADC::ADCDmaBehavior<Config, Dma, channel, priority, BufferSize>`**: the ADC
  samples continuously into its FIFO, the DMA drains it into one buffer while the other is
  handed to the callback, and the driver re-arms the channel by itself. `sampleRate` is
  checked at compile time to be reachable from the 48 MHz ADC clock.
- **A callback in interrupt context** that does a bounded amount of work
  (`std::ranges::minmax`, `fold_left`, in the narrowest integers `static_assert`s prove
  hold the sums, and a single-precision `sqrt`) and hands a small result to the loop
  through two slots and an atomic sequence number; the loop re-checks the sequence after
  its copy and takes the slot again if the interrupt reclaimed it mid-copy, a bounded
  number of times. The DMA interrupt runs at the lowest priority (`isrPriority = 3`): the
  reduction must not hold off the log backend's or the clock's interrupts.
- **A FIFO overrun**: the driver drops the buffer, realigns the stream by itself and counts
  it; `Adc::overruns()` goes into the log line. The callback gets only buffers whose
  channel attribution the hardware confirmed (with several channels:
  `Adc::channelAt(firstSlot, i)`, example 176).
- **The channel from the pin**: `Kvasir::ADC::channelOf(Pin::a0{})` in the log line, so
  the board decides which AINSEL channel A0 is.
- **What the numbers mean**: a signal on A0 shows as peak-to-peak and AC RMS in volts.

## Wiring

Something on A0: a microphone module, a function generator, or a finger (mains hum).
Open, the pin floats and the numbers are noise.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
24_adc_dma_capture: A0 (GPIO26, ADC channel 0) at 100 kS/s, 1000 samples per buffer (10ms), a line every 500ms
buffer #50 (50 since last line, 0 overruns): min 1.612 V max 1.688 V mean 1.650 V, peak-to-peak 0.076 V, AC rms 0.0180 V
```
