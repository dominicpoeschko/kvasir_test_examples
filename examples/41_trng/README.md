# 41_trng

The RP2350's true random number generator. Every 10 s the example draws a 32- and a
64-bit number, times one fill of the 192-bit entropy register, then draws 32768 numbers
and reports how evenly they fall into 32 bins. pico-examples' `system/rand`.
RP2350 only: the RP2040 has no TRNG, so the example is not in the `pico` / `pico_w` trees
(`RP2350_ONLY` in CMakeLists.txt; the net examples seed from the ring oscillator there).

## What it shows

- **`Kvasir::Trng::Trng<Config>`** (`chip/rp_common/Trng.hpp`), new for this example: the
  block as a Startup-list peripheral. `fill()` waits for and returns one fill (six words),
  `next32()` / `next64()` hand out words from a cached fill.
- **A wait with an end.** A generator that gives nothing (held in reset, or every run rejected)
  ends in `Trng::Failure` from `fill()` and `tryNext32()` after three runs of 200 ms or more, each
  restarted; `next32()`, which has no word to return, panics (cause timeout). The next call tries again.
- **Both cores may draw**: one lock is held over a draw and its fill. Not from an interrupt handler.
- **Checked versus raw samples.** This example runs checked (`rawSamples = false`): the
  block's von Neumann decorrelator and its statistical tests on, 250 rng_clk cycles between
  samples (the driver's default for it): uniform words, a fill in about 1.3 ms. A run the
  tests reject stops the generator (RP2350 data sheet 12.12.3); the driver restarts it,
  with a soft reset when AUTOCORR_ERR is set (only an RNG reset clears it), and counts
  `restarts()`. The data sheet's 20-25 cycles (12.12.2) are not enough at 150 MHz: there
  nearly every run failed a test, and the words that passed fell 36..208 % into the bins
  (87..122 % at 100, 94..106 % at 250, no better at 500 or 1000).
- **Raw samples are not uniform.** `rawSamples = true` (the driver's default, pico-sdk's
  `pico_rand` way) bypasses the decorrelator and the tests: a fill in a few microseconds,
  but neighbouring bits correlate - the bins spread 0..440 % (3..237 % at 17 cycles, the
  data sheet's minimum with the decorrelator bypassed, which the driver asserts). Raw bits
  are for a hash: `common/Entropy.hpp` stirs them through `Kvasir::Net::EntropyPool`.
- **The bins are a power of two**, asserted: `next32() % Bins` is only unbiased then. The
  bins' extremes come from `std::ranges::minmax`.
- **The network examples now seed from it**: `common/Entropy.hpp` stirs four fills through
  `Kvasir::Net::EntropyPool`, and `HW::Trng` is in every `net_*` Startup list.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
41_trng: TRNG, checked samples, 192 bit fills, a round every 10s
random 32 bits 0x..., 64 bits 0x...
one fill in ~1300µs: 0x... 0x... 0x... 0x... 0x... 0x...
32768 draws in 6965ms over 32 bins: expected 1024 per bin, smallest 959 (93 %), biggest 1092 (106 %); 1 runs restarted so far
```

Feather RP2350, `41_trng_sanitize`, 2026-10-13 (`kvasir_bench.py ub` = 0). A bin within +-10 % is chance at
1024 per bin; a spread like 36..208 % is the sample count (above).
