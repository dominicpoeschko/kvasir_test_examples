# 178_adc_isr_attribution

The interrupt-driven ADC stream (`Kvasir::ADC::ADCIsrBehavior`) checks the channel attribution of every batch it
drains against the hardware, and delivers a batch only after the check passed. Two channels whose values cannot be
confused - A0 pulled up to 3.3 V by its own pad, and the on-die temperature sensor (about 0.7 V) - so a sample on the
wrong channel shows at once. The stream runs at 50 kS/s; the example breaks it with a FIFO overrun (the ADC interrupt
masked until FCS.OVER) and with a stolen sample (one FIFO entry read behind the driver's back: the count is one short
and no FIFO flag says so), then stops and restarts it.

## What it shows

- **The check after each drain**: the interrupt drains at most the FIFO's 8 entries into a local batch; AINSEL must
  then name the channel of "samples delivered + drained + FIFO LEVEL" (the round robin steps AINSEL when a conversion
  completes, RP2040 datasheet 4.9.2.3, RP2350 12.4.3.3, so a conversion in flight is on AINSEL's channel). A mismatch
  seen in two snapshots, or FCS.OVER / UNDER, drops the batch, realigns on the first channel and counts it
  (`Adc::misalignments()`, `Adc::overruns()`). The check is the DMA mode's (`Detail::checkAttribution` in
  `chip_rp_common/AdcMath.hpp`, host test `chip_rp_common/tests/adc_math_test.cpp`; 176 shows the DMA side).
- **Delivered after the check**: no misattributed sample reaches the callback - `wrong samples 0` through every
  injection. The driver before this check counted on blindly: a stolen sample put every later sample on the other
  channel for good (7500 wrong samples in the five injections, both boards, until the next `start()`).
- **`start()` waits out a conversion in flight** (CS.READY stable for a whole conversion) before it writes AINSEL:
  the restart phase is as clean as the first.
- **What the interrupt costs**, timed with SysTick on the processor clock around the driver's handler (both chips;
  the RP2040's M0+ has no cycle counter): the Startup list takes `TimedAdc`, an `Adc` whose `Isr` is the timing
  wrapper.

## Wiring

None. A0 is pulled up by the RP's own pad; nothing should drive it.

## Expected log

`178_adc_isr_attribution_sanitize` on the Feather RP2350 and on the Pico (`kvasir_bench.py ub` = 0):

```
178_adc_isr_attribution: A0 (GPIO26, channel 0, pulled up) and the temperature sensor (channel 4), 50000 S/s
ADCISR|50kS/s|samples 55005, wrong samples 0, misalignments 0, overruns 0, last A0 3933 temp 894
ADCISR|cost|50kS/s|50003 runs, cycles min 368 avg 373 max 523 (core clock 125000000 Hz)
ADCISR|CHECK|samples arrive|ok
ADCISR|CHECK|every sample on its channel|ok
ADCISR|CHECK|nothing dropped|ok
ADCISR|overrun|samples 67516, wrong samples 0, misalignments 0, overruns 5, ...
ADCISR|CHECK|every overrun caught|ok
ADCISR|CHECK|no overrun sample delivered|ok
ADCISR|stolen|samples 80023, wrong samples 0, misalignments 5, overruns 5, ...
ADCISR|CHECK|every stolen sample caught|ok
ADCISR|CHECK|no misattributed sample delivered|ok
ADCISR|restarted|samples 130030, wrong samples 0, misalignments 5, overruns 5, ...
ADCISR|cost|restarted|50002 runs, cycles min 369 avg 371 max 383 (core clock 125000000 Hz)
ADCISR|CHECK|samples arrive|ok ... (three checks)
ADCISR|DONE|ok=10|fail=0
ADCISR|idle|...                    (once a second from then on)
```

Handler cycles (restarted phase, average, one sample per interrupt at 50 kS/s; "without check" = the handler before
the check, copied into this example and timed the same way; "first port" = the check as first ported, "now" = its
first snapshot inline, the rest out of line, table lookups instead of `%`):

| image | without check | first port | now | now, RAM image |
|---|---|---|---|---|
| Pico (RP2040, 125 MHz) sanitize | 224 | 429 | 371 | 374 (without check 221, first port 428) |
| Pico release_log | 127 | 263 | 240 | 241 (181, 262) |
| Feather (RP2350, 150 MHz) sanitize | 190 | 316 | 266 | 297 (191, 355) |
| Feather release_log | 153 | 217 | 203 | 207 (157, 218) |

A figure from a flash image carries an XIP-cache term that moves with the layout of the whole image, not with the
handler: on the Pico, unrelated code added to `main()` took the same handler from 261 to 206 cycles. The RAM column
is the same source built `RAM_ONLY` (no cache; a tree with `add_example(178_ram SOURCE 178_adc_isr_attribution
RAM_ONLY)`): the difference the code makes. What the check still costs per interrupt is
one more ADC register read than the handler without it (LEVEL, FIFO, then FCS, CS.AINSEL, FCS) and the compare.

Wait for a round with `kvasir_bench.py wait-for <build> 178_adc_isr_attribution_sanitize 'ADCISR\|DONE'`.
