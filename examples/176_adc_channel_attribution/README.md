# 176_adc_channel_attribution

The DMA ADC stream (`Kvasir::ADC::ADCDmaBehavior`) checks, at the end of every buffer, that its samples are on the
channels its count says, against the hardware, and never hands over a buffer it cannot prove. Two channels whose
values cannot be confused - A0 pulled up to 3.3 V by its own pad, and the on-die temperature sensor (about 0.7 V) -
so a sample on the wrong channel shows at once. The example runs the stream at 500 kS/s (DIV = 0, conversions back
to back) and breaks it with a held-off DMA (a FIFO overrun), then at 10 kS/s and breaks it with an AINSEL write in the
middle of a buffer (one sample gained or lost, as a stray conversion after a realign would).

## What it shows

- **The callback `(std::span<std::uint16_t>, std::size_t firstSlot)`**: sample `i` of a buffer is on channel
  `Adc::channelAt(firstSlot, i)`. With an odd buffer length (333) consecutive buffers start on different channels;
  the consumer never counts across buffers itself.
- **The end-of-buffer check**: the FIFO carries no channel number, so the attribution is a count. Right after the DMA
  is re-armed, AINSEL must name the channel the count says comes next (DMA TRANS_COUNT and FIFO LEVEL included). A
  buffer that fails, or that saw a FIFO overrun, is dropped, the stream realigned on the first channel, and
  `Adc::misalignments()` / `Adc::overruns()` count it. No wrong sample reaches the callback (`wrong samples 0`
  through every injection).
- **That the check holds at DIV = 0**, where a conversion is always in flight: the round robin moves AINSEL when a
  conversion completes (RP2040 datasheet 4.9.2.3, RP2350 12.4.3.3), so the in-flight conversion's channel is AINSEL.
- **The top rate is DIV = 0**: 500 kS/s arrives as 1500 buffers of 333 a second. DIV.INT = 95 (a paced period of 96
  clocks) would give half of that - the pacer skips every other conversion (measured on both chips; the driver never
  writes it, `AdcMath.hpp`, host test `chip_rp_common/tests/adc_math_test.cpp`).

The first 100 ms are not judged: the DMA interrupt's first run fetches its code into a cold XIP cache, and on the
RP2040 the sanitize image then takes longer than the FIFO's 8 entries (16 us at 500 kS/s) - the driver drops that
first buffer as an overrun, which is what it is for (`release_log` drops none).

## Wiring

None. A0 is pulled up by the RP's own pad; nothing should drive it.

## Expected log

`176_adc_channel_attribution_sanitize` on the Feather RP2350 and on the Pico (`kvasir_bench.py ub` = 0):

```
176_adc_channel_attribution: A0 (GPIO26, channel 0, pulled up) and the temperature sensor (channel 4), 333 samples a buffer
ADCATTR|500kS/s|buffers 1651, 825 starting off channel 0, wrong samples 0, misalignments 0, overruns 0, last A0 3886 temp 866
ADCATTR|CHECK|buffers arrive|ok
ADCATTR|CHECK|every sample on its channel|ok
ADCATTR|CHECK|buffers start on either channel|ok
ADCATTR|CHECK|no buffer dropped|ok
ADCATTR|overrun|buffers 2402, 1200 starting off channel 0, wrong samples 0, misalignments 0, overruns 5, ...
ADCATTR|CHECK|every overrun caught|ok
ADCATTR|CHECK|no overrun buffer handed over|ok
ADCATTR|10kS/s|buffers 2432, ...
ADCATTR|CHECK|buffers arrive|ok ... (four checks)
ADCATTR|shifted|buffers 2447, ..., wrong samples 0, misalignments 5, overruns 5, ...
ADCATTR|CHECK|every shift caught as a misalignment|ok
ADCATTR|CHECK|no shifted buffer handed over|ok
ADCATTR|DONE|ok=12|fail=0
ADCATTR|idle|...                    (once a second from then on)
```

On the Pico's sanitize image every `overruns` count is one higher (the cold first buffer, above). A
`ADCATTR|<phase>|first drop after ...` warning means a buffer was dropped in a phase that should have none. Wait for a round with
`kvasir_bench.py wait-for <build> 176_adc_channel_attribution_sanitize 'ADCATTR\|DONE'`.
