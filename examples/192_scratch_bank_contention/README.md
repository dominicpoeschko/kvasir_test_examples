# 192_scratch_bank_contention

Does the RP2040's SRAM4 bank give core 1 a quieter memory than the striped SRAM0..3, and does an interrupt handler
copied to SRAM5 enter more evenly than one in flash? Core 1 times a load/add/store kernel over 2 KiB, once in a plain
array (striped) and once in SRAM4, while core 0 idles, runs a memset over 64 KiB, or runs that memset with a DMA
channel copying 16 KiB back to back. The bus fabric's counters say how many accesses had to wait. Then a TIMER0 alarm
every 100 µs, its handler once in flash and once in SRAM5, under the same loads. RP2040 boards only (the RP2350 half
of the measurement is in kvasir_work `plans/modm_ideas/01_rp_scratch_banks.md`).

The measurement of that plan's step 0. Nothing needs to be wired.

## What it shows

- **`SCRATCH_BANKS` in `CMakeLists.txt`.** `[[KVASIR_CORE1_BSS]]` puts core 1's working set into SRAM4 (zeroed at
  boot), `[[KVASIR_CORE0_CODE]]` copies the handler into SRAM5. The same array without the attribute lands in the
  striped SRAM0..3 (RP2040 datasheet 2.6.2). The `SCRATCH|SETS` line prints both addresses.
- **The bus fabric's performance counters** (`BUSCTRL` PERFCTR0..3 / PERFSEL0..3, datasheet 2.1.1.2 and Table 9). A
  Startup entry whose `powerClockEnable` takes BUSCTRL out of reset (FirstInitStep holds every block of
  `chip/Blocks.hpp` in reset). Then "contested" events per bank: accesses that waited for another master. The counters
  are 24 bits and saturate; a reading of all ones adds `|SATURATED` to the line. They are cleared by a write (the SVD
  marks the field one-to-clear, so `Register::reset(field)`).
- **A handshake that touches no SRAM.** Core 0 sends the request through the SIO FIFO and core 1 sends the time back
  the same way. In the idle case core 0 polls only the FIFO.
- **Interrupt entry jitter without a cycle counter** (the Cortex-M0+ has no DWT). SysTick runs free on the core clock,
  with no interrupt. The handler reads its current value itself, so the spread of the interval between two entries is
  the spread of the entry latency, in core cycles. The vector table entry is the alarm driver's `onIsr` in flash for
  both handlers; what differs is the handler's own code. The first interval after the alarm is armed is not a period
  and is left out.

One sample = 1000 passes of the kernel; 7 samples per case, min / median / max. The counters are cleared before each
sample and read after it; each line shows the median of the 7. Each case runs twice, once per counter set: set A is
SRAM0..3 contested, set B is SRAM4 and SRAM5, contested and all.

## Expected log

Raspberry Pi Pico, 2026-10-31, release_log (the numbers; sanitize ran the same tour with 0 UB, its kernel takes
156 ms a sample):

```
SCRATCH|SETS|striped at 0x2001c2d0|SRAM4 at 0x20040000
SCRATCH|KERNEL|striped|idle|41073us / 41073us / 41074us|contested sram0..3 28 28 36 29|sram4 0 of 0|sram5 0 of 0
SCRATCH|KERNEL|SRAM4|idle|41072us / 41072us / 41073us|contested sram0..3 0 0 0 0|sram4 0 of 1024000|sram5 0 of 0
SCRATCH|KERNEL|striped|memset 64 KiB|42101us / 42108us / 42110us|contested sram0..3 32000 31831 31827 31831|sram4 0 of 0|sram5 0 of 0
SCRATCH|KERNEL|SRAM4|memset 64 KiB|41104us / 41104us / 41105us|contested sram0..3 0 0 0 0|sram4 0 of 1024000|sram5 0 of 0
SCRATCH|KERNEL|striped|memset + DMA 16 KiB|42032us / 42039us / 42052us|contested sram0..3 158000 156442 156155 158610|sram4 0 of 0|sram5 0 of 0
SCRATCH|KERNEL|SRAM4|memset + DMA 16 KiB|41886us / 41887us / 41888us|contested sram0..3 51893 49520 48657 49888|sram4 0 of 1024000|sram5 0 of 0
SCRATCH|ISR|handler in flash|idle|interval 12499 / 12500 / 12501 / 12501 cycles (min / median / p99 / max)|spread 2|min at #3, max at #2
SCRATCH|ISR|handler in SRAM5|idle|interval 12499 / 12501 / 12501 / 12501 cycles (min / median / p99 / max)|spread 2|min at #1, max at #0
SCRATCH|ISR|handler in flash|memset + DMA 16 KiB|interval 12493 / 12500 / 12502 / 12506 cycles (min / median / p99 / max)|spread 13|min at #374, max at #375
SCRATCH|ISR|handler in SRAM5|memset + DMA 16 KiB|interval 12496 / 12500 / 12504 / 12504 cycles (min / median / p99 / max)|spread 8|min at #72, max at #83
SCRATCH|DONE|round=3|dma refused=0
```

How to read it:
- **The kernel.** In SRAM4 nothing waits: 0 contested out of 1 024 000 accesses (the kernel's two accesses per word,
  512 words, 1000 passes) in every case. Against a memset on core 0 that is 2.4 % faster than striped (41 104 vs
  42 108 µs; ~32 000 waits per bank there). With the DMA as well it is only 0.35 % (41 887 vs 42 039 µs). The
  remaining contention in SRAM0..3 (~50 000 a bank) is core 0 against the DMA, which SRAM4 does not take part in.
  Idle, the two are equal.
- **The handler.** A period is 12 500 cycles (100 µs at 125 MHz). Idle, both placements enter within 2 cycles. Under
  memset + DMA, both within 8-13 cycles. The XIP cache keeps the flash handler hot, so SRAM5 buys nothing measurable
  here; a handler that misses the cache (large, or rarely run) is the case this does not measure.
- **The first round's first sample** can be a few hundred µs slow (cold XIP cache); look at the later rounds.

## Run it

```bash
K=Kvasir_SDK/tools/kvasir_bench.py B=test_examples/build_pico T=192_scratch_bank_contention_release_log
python3 $K printer start $B $T
python3 $K flash $B $T
python3 $K wait-for $B $T 'round=2' --timeout 60
python3 $K log $B $T --since-mark --grep 'SCRATCH'
```

Judge a change with `_sanitize` and `kvasir_bench.py ub`.
