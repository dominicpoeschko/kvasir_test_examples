# 93_soft_float_check

The floating-point runtime - compiler-rt's soft-float routines and their `__aeabi_*` wrappers -
checked bit for bit against the compiler's own constant evaluation.

## What it shows

- **Which operations are calls**: every double operation on both cores (the RP2350's Cortex-M33 has
  a single-precision FPU only) and every float operation on the RP2040 goes through compiler-rt:
  `__aeabi_dadd/dsub/dmul/ddiv`, the compares `__aeabi_dcmp{eq,lt,le,gt,ge}` (which call
  `__nedf2`/`__gtdf2`), the conversions `__aeabi_d2f/f2d/i2d/d2iz/l2d/d2lz`. **On the RP2350 most of the double
  ones run on the double-precision coprocessor since 2026-10-12** (chip_rp2350 `dcp_double.S`, `KVASIR_RP2350_DCP`),
  which flushes subnormals to zero: with `KVASIR_RP2350_DCP` defined the compares expect `denorm_min` to compare as
  0.0. 133_dcp_double holds the DCP against compiler-rt's own routines; with `-DKVASIR_RP2350_DCP=OFF` this example
  checks compiler-rt alone again.
- **One expression, two evaluations**: the compiler computes each result as a constant expression
  (IEEE round to nearest - the reference); the firmware computes it again at run time with the
  operands read through `volatile`, so it is really a call. The bits must agree (a NaN: both NaN).
- **The cases**: 16 finite doubles, every pair through `+ - * /` (1024); a hand table of what a
  constant expression refuses to compute - division by zero, inf - inf, overflow to infinity, NaN
  operands, signed zeros (18); the six relations over 22 values including `-0.0`, both infinities,
  a NaN, the denormals and the largest double (484); double <-> float, int32/int64 -> double, and
  truncation to int32/int64 (74). The edge table's divisions by zero run with UBSan's
  `float-divide-by-zero` check off (`[[gnu::no_sanitize]]`): IEEE defines them, C++ does not.

Why it exists: compiler-rt 23.1.2's optimized soft-float assembly was built without
`COMPILER_RT_ARMHF_TARGET` (Kvasir_SDK `lib/compiler-rt/compiler-rt.cmake`). On the hard-float RP2350
`__aeabi_dcmplt` then handed its core-register operands to a `__nedf2` that reads `d0`/`d1`: every
double compare answered "less" (`2.0 == 2.0` false), and UBSan's float-cast-overflow check, itself a
double compare, reported harmless casts. This example fails on such a build.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
93_soft_float_check: 16 x 16 operand pairs per operation, 18 edge cases, 22 x 22 compares
SOFTFP|DONE|ok=1600|fail=0
```

A failure logs `SOFTFP|FAIL|<what>|a=...|b=...|got ...|expected ...` (the first 12, as bit
patterns) before the DONE line.

## Run it

```bash
B=test_examples/build T=93_soft_float_check_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for $B $T 'SOFTFP\|DONE' --timeout 10
python3 Kvasir_SDK/tools/kvasir_bench.py ub $B $T
```
