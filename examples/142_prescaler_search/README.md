# 142_prescaler_search

The divider searches of `Kvasir_SDK/src/kvasir/Util/Prescaler.hpp` for hardware whose dividers are not a range: a list
with gaps (`Prescaler::fromList`) and powers of two (`Prescaler::fromPowerOfTwo` with `Pow2{minExp, maxExp}`), and an
error too small for ppm (`Result::errorPpb`). Every number is computed and `static_assert`ed at compile time; the board
prints the table and checks each row again at run time. It judges itself: `PRESCALER|DONE|ok=..|fail=..`.

## What it shows

- **`fromList` on the SAM D21 TC prescaler**: CTRLA.PRESCALER is DIV1, 2, 4, 8, 16, 64, 256, 1024 (SAM D21/DA1 data
  sheet DS40001882L, 30.8.1 "Control A", PRESCALER[2:0] - there is no /32 and no /128). 2 MHz from a 48 MHz GCLK_TC
  is therefore /16 (3 MHz, +500 000 ppm), where `fromRange` over 1..1024 would pick /24 (exact).
- **`fromPowerOfTwo` with `Pow2` on the SAM D21 GCLK generator with GENCTRL.DIVSEL = 1**: the generator then divides
  its source by 2^(GENDIV.DIV + 1) (15.8.4 "Generic Clock Generator Control", DIVSEL), so `minExp = 1`; generators
  3 to 8 have DIV[7:0] and a maximum division factor of 512 = 2^9 (15.8.5 "Generic Clock Generator Division"), so
  `maxExp = 9`. The setting is the exponent; GENDIV.DIV is the exponent - 1.
- **`Result::errorPpb` next to `errorPpm`**: /16 for a wanted 2 999 999 Hz gives 3 MHz, 1e6 / 2 999 999 = 0.33 ppm -
  0 ppm rounded, 333 ppb. Both are exact integer arithmetic (rounded half up), the same as the host test's
  (`Kvasir_SDK/tests/util_prescaler_tests.cpp`).
- **The header is chip-agnostic**: the numbers are a SAM D21's, the example runs on the RP boards (no SAM board on a
  probe here).

## Wiring

None.

## Expected log

Feather RP2350 and Pico, `142_prescaler_search_sanitize` (2026-10-18; `kvasir_bench.py ub` = 0 on both; the table is
the same on both):

```
142_prescaler_search: SAM D21 TC and GCLK dividers from 48 MHz, computed at compile time
PRESCALER|ROW|TC fromList|wanted 750000 Hz|setting 64|achieved 48000000/64 Hz|0 ppm|0 ppb|ok
PRESCALER|ROW|TC fromList (gap: no /32)|wanted 2000000 Hz|setting 16|achieved 48000000/16 Hz|500000 ppm|500000000 ppb|ok
PRESCALER|ROW|for comparison fromRange 1..1024|wanted 2000000 Hz|setting 24|achieved 48000000/24 Hz|0 ppm|0 ppb|ok
PRESCALER|ROW|TC fromList|wanted 100000 Hz|setting 1024|achieved 48000000/1024 Hz|-531250 ppm|-531250000 ppb|ok
PRESCALER|ROW|TC fromList, ppm rounds to 0|wanted 2999999 Hz|setting 16|achieved 48000000/16 Hz|0 ppm|333 ppb|ok
PRESCALER|ROW|GCLK fromPowerOfTwo (exponent)|wanted 1000000 Hz|setting 6|achieved 48000000/64 Hz|-250000 ppm|-250000000 ppb|ok
PRESCALER|ROW|GCLK fromPowerOfTwo, maxExp 9|wanted 100000 Hz|setting 9|achieved 48000000/512 Hz|-62500 ppm|-62500000 ppb|ok
PRESCALER|DONE|ok=7|fail=0
```
