# 133_dcp_double

RP2350 only. The compiler runtime's double functions run on the RP2350's double-precision coprocessor (DCP,
datasheet 3.6.2) instead of soft-float. chip_rp2350 links `src/chip/dcp_double.S` in place of the runtime's
functions (`--wrap=<name>`, see `cmake/chip.cmake`) and enables coprocessor 4 on both cores. This example holds every
replaced function against the runtime's own and measures both. It also uses the DCP from an interrupt that lands in the
middle of main's operations, and from core 1. It judges itself: `DCP|DONE|ok=25|fail=0`.

`dcp_double.S` is pico-sdk 2.3.1's `double_aeabi_dcp.S` with its DCP macros, flattened like chip_rp2040's
`divider.S`. It is on by default; `-DKVASIR_RP2350_DCP=OFF` (cache) puts the soft-float runtime back.

## What it shows

- **Results, bit for bit.** Each replaced function is checked against `__real_<name>`: compiler-rt in a clang tree,
  libgcc in a gcc tree. The wrap keeps the runtime's own reachable under that name. The functions are
  `__aeabi_dadd/dsub/drsub/dmul/ddiv`, the six `__aeabi_dcmp*`, the three flag-setting `__aeabi_cd*cmp*`,
  `__aeabi_d2f/i2d/ui2d/d2iz/d2uiz` and `sqrt`. The operands are 32 edge values crossed with each other, then 20 000
  random pairs:
  - the edge values are signed zeros, subnormals, infinities, NaNs, rounding ties and the int limits
  - the random pairs mix raw bit patterns, moderate values and near-cancellation

  A difference is a failure, except in these classes, each counted in the function's `CHECK` line:
  - `flushed`: **the DCP flushes a subnormal operand or result to zero** (datasheet 3.6.2: "IEEE-compliant
    operations with the exception that denormals are flushed to zero on input and output"). A result that soft-float
    rounds up to the smallest normal is flushed as well, because tininess is detected before rounding.
  - `nan_payload`: both results are NaN with different bits.
  - `undefined_diff`: an integer conversion outside the range C defines.
  - `reference_wrong`: a sum the runtime rounded wrong and the DCP rounded right. An exact integer check decides it
    (`Exact::correctlyRounded`). libgcc 16.2.0 (`thumb/v8-m.main+fp/hard`) rounds some sums of operands 32 binades
    apart one unit off; the gcc tree logs them as `DCP|REFERENCE` lines.
- **Cycles** per call, DCP against soft-float, and for a plain `a + b`, which is the DCP call when the wrap is on.
- **Interrupts.** A TIMER alarm every 13 µs does double arithmetic of its own while main runs a chain of 200 000
  steps. The chain ends with the same bits as without the interrupt. The interrupt checks the DCP's *engaged* flag
  first, so the run shows how often it landed inside one of main's sequences. Each routine saves and restores the DCP
  state for exactly that case (datasheet 3.6.2.4); Kvasir's interrupt handlers need nothing for it.
- **Core 1** runs the same chain on its own DCP. Its CPACR mask enables cp4 (`chip/StartUp.hpp`).

A trap this example fell into: reading the engaged flag with the `mrc` form of PCMP (that is RCMP, a compare's last
read) **clears** it. Every routine the interrupt then called skipped the save, and main's chain came out different.
The flag is read with `mrc2`, as pico-sdk's `PCMP` macro does.

## Wiring

None.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py
python3 $K flash test_examples/build 133_dcp_double_sanitize
python3 $K wait-for test_examples/build 133_dcp_double_sanitize 'DCP\|DONE' --timeout 60
python3 $K ub test_examples/build 133_dcp_double_sanitize
```

The cycle numbers come from `133_dcp_double_release_log`.

## Expected log

Feather RP2350, `133_dcp_double_sanitize` (clang and gcc): `ok=25|fail=0`, `ub` = 0. The lines that matter
(clang, release_log for the cycles):

```
DCP|CHECK|dadd|n=21024|diff=0|flushed=56|nan_payload=4|undefined_diff=0|reference_wrong=0
DCP|CHECK|dmul|n=21024|diff=0|flushed=236|nan_payload=10|undefined_diff=0|reference_wrong=0
DCP|CHECK|dcmpeq|n=21024|diff=0|flushed=19|nan_payload=0|undefined_diff=0|reference_wrong=0
DCP|CHECK|sqrt|n=40096|diff=0|flushed=10|nan_payload=19853|undefined_diff=0|reference_wrong=0
DCP|CHECK|d2iz|n=40096|diff=0|flushed=0|nan_payload=0|undefined_diff=17|reference_wrong=0
DCP|CYCLES|loop|10
DCP|CYCLES|dadd|dcp=41|soft=77
DCP|CYCLES|dsub|dcp=42|soft=76
DCP|CYCLES|dmul|dcp=58|soft=84
DCP|CYCLES|ddiv|dcp=89|soft=136
DCP|CYCLES|dcmplt|dcp=42|soft=64
DCP|CYCLES|sqrt|dcp=77|soft=1545
DCP|CYCLES|d2f|dcp=27|soft=37
DCP|CYCLES|d2iz|dcp=30|soft=38
DCP|CYCLES|i2d|dcp=22|soft=26
DCP|CYCLES|a+b|41|dcp dadd 38|soft dadd 76
DCP|ISR|chain 0xea1e952599d75abe quiet, 0xea1e952599d75abe with 46007 interrupts (15573 found the DCP engaged, 0 wrong), ...
DCP|CORE1|running true|done 1|chain 0xea1e952599d75abe|...
DCP|DONE|ok=25|fail=0
```

Each `CYCLES` figure includes the measuring loop (the `loop` line; subtract it). Without the loop the DCP takes:

| operation | DCP | soft-float |
|---|---|---|
| dadd | 31 cycles | 67 |
| dmul | 48 | 74 |
| ddiv | 79 | 126 |
| sqrt | 67 | 1535 |

The gcc tree adds `DCP|REFERENCE|dadd|a=0xc1e0000000000000|b=0x3fdfffffffffffff|dcp=0xc1dfffffffe00000
(exact)|runtime=0xc1dfffffffe00001` and five more such lines (`reference_wrong=2/3/3` for dadd/dsub/drsub).
