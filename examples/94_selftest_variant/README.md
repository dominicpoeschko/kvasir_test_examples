# 94_selftest_variant

Compile-time self-tests that run in one build variant only (`kvasir/Util/SelfTest.hpp`, 2026-10-03).

## What it shows

- **A self-test block**: `Example::isqrt` is checked by `static_assert`s over every n below 2^11 and around the
  squares up to 2^32, inside `#if KVASIR_SELFTEST`.
- **One variant evaluates it**: `kvasir_executable_variants` defines `KVASIR_SELFTEST=1` in the variant named by
  `SELFTEST_VARIANT` (`debug` unless the firmware names another, or `all` / `none`) and `0` in the other three.
  A self-test proves the same thing in every variant; a big one is expensive - water_mix's regulator simulation was
  39 s of each variant's 52 s compile, 13 s without. Code built without that function (a host test, a single
  `target_configure_kvasir` target) gets the header's default, 1, and checks everything.
- **Run-time checks stay everywhere**: six values go through `isqrt` at run time in every variant.

To see that the block is evaluated in `debug` only, make `smallRange()` `return false;`: `94_selftest_variant_debug`
stops compiling, the other three variants still build.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
SELFTEST|DONE|compile_time_selftests=1|runtime_fail=0          (debug)
SELFTEST|DONE|compile_time_selftests=0|runtime_fail=0          (release_log, sanitize)
```

`release` logs nothing (no logging in that variant).

## Wiring

None.

## Run it

```bash
B=test_examples/build T=94_selftest_variant_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for $B $T 'SELFTEST\|DONE' --timeout 10
python3 Kvasir_SDK/tools/kvasir_bench.py ub $B $T
```
