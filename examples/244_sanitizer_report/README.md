# 244_sanitizer_report

Undefined behaviour met in a `sanitize` image: it is logged and counted, and the program goes on. `kvasir_bench.py ub`
reads the count.

## What it shows

- **The report** (`kvasir/Runtime/ubsan.hpp`): three steps do on purpose what the standard leaves undefined - a shift
  by more than the width, a signed sum past the end, the lowest number negated. Each writes one error line,
  `UB: <kind> at <address>`. The address is the one behind the check: `ub` and `llvm-addr2line` give its function and
  file. The line is often 0, clang gives the code of a check none; `llvm-objdump -d` around the address shows the check.
  A gcc build names file, line and column in the log line itself.
- **The count**: `Kvasir::Ubsan::ubsanReports`, how many reports since boot and where the last one was. It is in RAM, so
  it holds what a log line that got lost would have said. `kvasir_bench.py ub` reads it: `0 sanitizer reports since boot`
  and exit 0, or the count, the last place and **exit 3**. So a script runs a test on the sanitize image and asks `ub`
  behind it.
- **A report is not the end**: the image goes on behind each step, with a value nobody may rely on, and judges by the
  count that each step was reported once. A real program with a report has a bug to mend: exit 3 is a failed test, also
  where all else passed. Here it is what the example is for.
- **Two kinds cannot go on**: an unreachable place reached and a function left without its return value. The compiler
  has no code behind them, so they panic (`Cause::undefinedBehaviour`): [80_panic_reboot](../80_panic_reboot), step 7.
- **Only the sanitize variant looks**: in the others nothing checks the steps, so the image leaves them out and says so,
  and `ub` refuses the target (`it is not a sanitize build`).

## Wiring

None.

## Running it

```sh
B=build_pico2 T=244_sanitizer_report_sanitize K=../Kvasir_SDK/tools/kvasir_bench.py
python3 -B $K printer start $B $T      # --jlink "<your J-Link>" or --debug-probe <where>, unless the tree names one
python3 -B $K flash $B $T
python3 -B $K wait-for $B $T 'UBREPORT\|DONE' --timeout 10
python3 -B $K ub $B $T                 # exit 3
python3 -B $K printer stop $B $T
```

## Expected log

Pico 2 W, the sanitize image:

```
UB: shift_out_of_bounds at 0x10003fbd
UBREPORT|STEP|1U shifted by 40|reported once, went on
UB: add_overflow at 0x10003fe5
UBREPORT|STEP|INT32_MAX + 1|reported once, went on
UB: negate_overflow at 0x10004013
UBREPORT|STEP|-INT32_MIN|reported once, went on
UBREPORT|DONE|ok=3|fail=0
```

`kvasir_bench.py ub` behind it, exit 3:

```
3 SANITIZER REPORT(S) since boot; the last one returned to 0x10004013  (anonymous namespace)::negateTheLowest()  test_examples/examples/244_sanitizer_report/main.cpp:0
  (the log has an error line 'UB: <kind> at <address>' per report - crit for the two that end the run -
  if a printer ran)
```

`release_log` and `debug` (read from the code, not run on a board):

```
UBREPORT|SKIP|no sanitizer in this variant: flash 244_sanitizer_report_sanitize
UBREPORT|DONE|ok=0|fail=0
```
