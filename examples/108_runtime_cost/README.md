# 108_runtime_cost

What the operations every firmware leans on cost in processor cycles: the C library's memory
functions, `std::atomic`, division, floating point, the clock, a periodic timer, a byte queue and a
log line. The instrument for a change to compiler flags or to the runtime libraries
(kvasir_work `plans/binary_quality`): run it before and after, on both cores.

## What it shows

- **A cycle count without a debugger or a timer of its own**: the SysTick clock ticks at the
  processor clock, so `Clock::now()` around a loop is that loop in cycles, on the Cortex-M0+ as on
  the Cortex-M33.
- **The fastest of five runs** of 500 calls each (50 for a log line): an interrupt or a cold XIP
  cache line makes a run slower, never faster. A matching loop without the operation - the same
  volatile reads, the same store, for the memory functions a call that does nothing - is taken off,
  so a line is the operation alone. What the core does inline comes out near 0.
- **Which operations are library calls on which core**: on the RP2040 every float and double
  operation (`float /` 444 cycles, `double /` 963) and `atomic fetch_add` (22); on the RP2350 the
  atomics and float are instructions and double is the DCP coprocessor (27 to 69 cycles). A 64-bit
  division is 129 (RP2040) and 152 (RP2350) cycles.
- **How to keep the optimiser honest**: operands read through `volatile`, results stored to
  `volatile`, an empty `asm volatile` with a `"memory"` clobber after a copy into a buffer nobody
  reads, and an atomic that is written once (an atomic that is only read is a constant).

A log line that finds the RTT buffer full is dropped, which is cheaper than writing it: the three
log measurements need a running log printer (10 ms before each run let it empty the buffer). The
probe lines themselves are `debug` level: `log --level info` hides them.

## Wiring

None.

## Expected log

`release_log` on the Feather (2026-10-21, clang 23.1.1; the uncommitted refactor trees). The numbers move
with the compiler, the flags and the runtime libraries - that is the point; they repeat to the cycle
between runs of one image (the log lines to about 1 cycle).

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
108_runtime_cost: cycles per call, the fastest of 5 runs of 500 calls (50 for a log line), the empty loop taken off
COST|memcpy aligned|bytes=1|cycles=19.0
COST|memcpy unaligned|bytes=1|cycles=19.0
COST|memset aligned|bytes=1|cycles=25.0
COST|memmove overlapping|bytes=1|cycles=20.0
COST|memcpy aligned|bytes=4|cycles=20.0
COST|memcpy unaligned|bytes=4|cycles=26.0
COST|memset aligned|bytes=4|cycles=24.0
COST|memmove overlapping|bytes=4|cycles=21.0
COST|memcpy aligned|bytes=16|cycles=43.0
COST|memcpy unaligned|bytes=16|cycles=55.0
COST|memset aligned|bytes=16|cycles=38.0
COST|memmove overlapping|bytes=16|cycles=38.0
COST|memcpy aligned|bytes=64|cycles=67.0
COST|memcpy unaligned|bytes=64|cycles=103.0
COST|memset aligned|bytes=64|cycles=49.0
COST|memmove overlapping|bytes=64|cycles=80.0
COST|memcpy aligned|bytes=256|cycles=178.0
COST|memcpy unaligned|bytes=256|cycles=259.0
COST|memset aligned|bytes=256|cycles=109.0
COST|memmove overlapping|bytes=256|cycles=248.0
COST|memcpy aligned|bytes=1024|cycles=622.0
COST|memcpy unaligned|bytes=1024|cycles=895.0
COST|memset aligned|bytes=1024|cycles=349.0
COST|memmove overlapping|bytes=1024|cycles=920.0
COST|atomic<u32> load|cycles=0.0
COST|atomic<u8> load|cycles=0.0
COST|atomic<u32> store|cycles=1.0
COST|atomic<u32> fetch_add|cycles=7.0
COST|u32 / u32|cycles=7.9
COST|u64 / u64|cycles=152.0
COST|u64 / 1000|cycles=158.0
COST|float +|cycles=8.0
COST|float *|cycles=8.0
COST|float /|cycles=21.0
COST|double +|cycles=26.9
COST|double *|cycles=43.9
COST|double /|cycles=69.0
COST|Clock::now()|cycles=41.0
COST|Every::due() not due|cycles=51.0
COST|Every32::due() not due|cycles=54.0
COST|Every32<milli>::due() not due|cycles=184.0
COST|Queue push 64 + pop 64|cycles=207.0
COST|Queue<100> push 1 + pop 1|cycles=27.0
COST|log line, no argument|cycles=563.9
COST|log line, one u32|cycles=692.1
COST|log line, three u32|cycles=868.7
COST|DONE|lines=46
```

The same image on the Pico (RP2040, 125 MHz), the lines that differ in kind: `memcpy aligned|bytes=1024`
777.0, `memcpy unaligned|bytes=1024` 3150.0, `memset aligned|bytes=1024` 509.0, `memmove
overlapping|bytes=1024` 1384.0, `atomic<u32> fetch_add` 21.9, `u32 / u32` 21.0, `u64 / u64` 129.0,
`float +` 71.0, `float /` 444.0, `double +` 286.0, `double /` 963.0, `Clock::now()` 57.9, `log line, no
argument` 870.6, `log line, one u32` 1020.5, `log line, three u32` 1301.6 (the log lines since 2026-10-21, below).

**What a log line costs, and why it doubled since 2026-10-05** (474 -> 975 on the Feather, 762.5 -> 1318.5
on the Pico; kvasir_work `plans/refactor_analysis/verify_cp8/log_cost.md`): `LossPolicy::Counted<>`
(on in `common/HWConfigCommon.hpp` since 2026-10-10) is about +100 cycles, the frame CRC-8 (remote_fmt
`REMOTE_FMT_FRAME_CHECK`, on since 2026-10-12) about +414 (Feather) and +505 (Pico) - `108_runtime_cost_nocheck`
measures the same image without it: 561.0 / 645.0 / 830.1 on the Feather, 813.5 / 946.4 / 1177.5 on the
Pico. Half of the CRC's cost was the encoder running it twice over the bytes staged at the end of a record.

**Since 2026-10-21 (remote_fmt static type descriptors):** the CRC runs once over each byte and from a
256-entry table, and no type bytes go out - integers as LEB128, the descriptors in the catalog. The log lines went
974.7 / 1251.3 / 1692.6 -> 610.5 / 725.0 / 922.0 on the Feather and 1318.5 / 1659.0 / 2237.9 -> 916.0 / 1077.4 /
1355.9 on the Pico (`release_log`; `sanitize` 1905.0 / 2146.0 / 2515.9 and 2379.0 / 2630.4 / 3034.9, 0 reports).
Then (same day) 32-bit integers stay LEB128 while 16- and 64-bit ones - the time stamp every line carries - go
out raw: a wire byte costs about what a LEB128 step does, and the time stamp's 64-bit zigzag + 5-7 LEB128 steps cost
more than one 8-byte store (kvasir_work `plans/remote_fmt_static_descriptors/raw_ints.md`). The log lines went to
563.9 / 692.1 / 868.7 on the Feather and 870.6 / 1020.5 / 1301.6 on the Pico (`sanitize` 1990.0 / 2248.0 / 2606.2 and
2576.1 / 2851.0 / 3223.1, 0 reports), 3 wire bytes more a line.

## Run it

```bash
K=Kvasir_SDK/tools/kvasir_bench.py B=test_examples/build T=108_runtime_cost_release_log
JLINK_PROBE="Base Black" python3 $K printer start $B $T    # the Pico: build_pico, JLINK_PROBE=EDU
python3 $K flash $B $T
python3 $K wait-for $B $T 'COST\|DONE' --timeout 40
python3 $K log $B $T --since-mark --last 200 --grep 'COST\|'
```

`release_log` for the numbers; `108_runtime_cost_sanitize` and `kvasir_bench.py ub` to check the
example itself (0 reports on both boards, 2026-10-05).
