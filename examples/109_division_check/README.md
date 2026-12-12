# 109_division_check

Integer division at run time - the routines behind `/` and `%` on 64-bit and 32-bit integers -
checked against the compiler's own constant evaluation.

## What it shows

- **Which divisions are calls**: a 64-bit division on every core here (`__aeabi_uldivmod`,
  `__aeabi_ldivmod`); a 32-bit one on the Cortex-M0+ (`__aeabi_uidiv`, `__aeabi_idiv`), where the
  Cortex-M33 has the `UDIV` / `SDIV` instructions.
- **Where they end**: on the RP2350 (and the Cortex-M4) in Kvasir's `__udivmoddi4`, which divides in
  at most three 32-bit `UDIV`s (Kvasir_SDK `lib/compiler-rt/builtins/kvasir/udivmoddi4_udiv.c`,
  Hacker's Delight 9-4 and 9-5) instead of compiler-rt's one bit per turn: a `u64 / u64` 877 -> 157
  cycles, a `u64 / 1000` 1090 -> 163 (108_runtime_cost, 2026-10-05). On the RP2040 the chip package
  wraps every one of these calls onto the hardware divider (`chip_rp2040/cmake/chip.cmake`).
- **One expression, two evaluations**: the compiler computes each result as a constant expression
  (the reference); the firmware computes it again with the operands read through `volatile`, so it
  is the runtime's division. Quotient and remainder must agree.
- **The cases**: every pair of 24 values around the boundaries a 64-bit division branches on (16,
  32, 48 and 64 bits; divisors of one and of two words; both signs) through unsigned and signed `/`
  and `%` (2302 checks: `INT64_MIN / -1` is left out), the same over 12 values in 32 bits (574),
  and dividends at, one above and one below a multiple of each divisor, where a quotient estimate
  that is one off would show (364).

Division by zero is not exercised: it is a fault (Cortex-M33: `DIV_0_TRP`) or a panic
(`__aeabi_idiv0` / `__aeabi_ldiv0`), as before.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
109_division_check: 24 x 24 operand pairs in 64 bits, 12 x 12 in 32 bits, unsigned and signed, / and %
DIV|DONE|ok=3240|fail=0
```

A failure logs `DIV|FAIL|<what> <bits> bit|a=...|b=...|got ...|expected ...` (the first 12) before
the DONE line.

## Run it

```bash
K=Kvasir_SDK/tools/kvasir_bench.py B=test_examples/build T=109_division_check_sanitize
JLINK_PROBE="Base Black" python3 $K printer start $B $T    # the Pico: build_pico, JLINK_PROBE=EDU
python3 $K flash $B $T
python3 $K wait-for $B $T 'DIV\|DONE' --timeout 20
python3 $K ub $B $T
```

Run on the Feather and on the Pico in sanitize on 2026-10-05: `ok=3240|fail=0`, 0 sanitizer reports.
The routine itself has a host test against the host's division (Kvasir_SDK
`tests/udivmoddi4/`, 28.7 million divisions).
