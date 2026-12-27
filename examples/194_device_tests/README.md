# 194_device_tests

On-device tests with `Kvasir::Test` (Kvasir_SDK `src/kvasir/Test/`): eight tests listed by hand, a run that goes on
across a panic, a fault and a watchdog reset, judged by the host tool `Kvasir_SDK/tools/kvasir_test.py` - or by
itself, when no host asks: `TEST|DONE|pass=..|fail=..|skip=..|boots=..|seq=..`.

## What it shows

- **Tests are types, listed by hand** (`kvasir/Test/Test.hpp`): `KVASIR_TEST(Suite, Name)` defines
  `KvasirTests::Suite::Name` (CamelCase: a test is a struct), `KVASIR_TEST_WITH(Suite, Name, {.outcome = ..., .cause = ...})` gives it options,
  `KVASIR_TEST_SUITE(Suite, A, B)` a `Kvasir::Test::List`; the image's list is a `List` of tests and suites, flattened
  in order (a test's index is its position). A test defined but not listed is in the image anyway (clang images: its
  body is `used` + `retain`); `kvasir_test.py list` names it as an error. arm-none-eabi-gcc ignores `retain`, so its
  images drop an unlisted body and the check only works on clang images.
- **`KVASIR_EXPECT_*` goes on, `KVASIR_REQUIRE_*` ends the test**, both log the expression and the two operands
  (`TEST|EXPECT|<index>|a == b failed: 1 vs 2`) - integers compared by value as `KVASIR_CHECK*` compares them;
  `KVASIR_SKIP("reason")` skips (`Bench.HasMagnet`).
- **A run that survives the resets** (`kvasir/Test/Runner.hpp`): the run state (`kvasir_test_run`, a CRC-checked
  `Persistent` in `.noInit`) is stored before every test with that test "in flight". `Panic.CheckFailed` must panic
  (a failed `KVASIR_CHECK_NE`): the image's default panic reaction records it and reboots the chip; the next boot
  takes the record (`Boot::ReportInMain` in the Startup list: the runner reports the boot itself), judges the test
  against `Outcome::panic` with `Cause::checkFailed` (`TEST|AFTER|...|pass|asExpected`) and runs its second half,
  `KVASIR_AFTER_RESET(Panic, CheckFailed)` (the record names a site). `Fault.BusLoad` must fault (a load from the
  chip's unmapped address, `Fault::Inject::busFaultLoad()`): a fault record and a panic "fault". `Watchdog.Fires`
  hangs: the runner arms `ChipWatchdog<TestWatchdog>` (500 ms, `pauseOnDebug = false` - the RP watchdog pauses while
  the probe reads), announces the reset to the printer first (it stays away 2 s), and the next boot sees a watchdog
  reset kind and no record.
- **Perf** (`KVASIR_PERF_TEST`, `kvasir/Test/Perf.hpp`): `Memcpy.OneKib`, 64 samples after a warm-up iteration,
  min/mean/max in DWT cycles on the RP2350 (`CoreCycles<Clock>` = `DwtCycles`: DWT_CTRL read 0x40000001 on the
  Feather, NOCYCCNT 0 - a counter despite the data sheet's Table 149 reset value), in microseconds on the RP2040
  (`ClockCycles`: the M0+ has no cycle counter).
- **A test for one chip only**: `Dwt.Counts` has `.enabled = !rp2040` - SKIP `disabled` on the Pico; its body keeps the
  DWT part under `#if KVASIR_CORE_HAS_CYCLE_COUNTER` (the body is compiled on both).
- **The host's request**: with a printer listening the image waits up to `hostWait` (3 s) after `TEST|READY` for
  `kvasir_test_request` (written through the printer: a selection, a seq, stop-at-first-failure); without one it runs
  every test. After DONE it idles (StackProtector's turn), says DONE again every 5 s and takes a new request.

| test | outcome | passes when |
|---|---|---|
| `Rollover.Wraps` | returns | `Rollover<uint32_t, 24>` wraps at 2^24, distance 1 across the wrap |
| `Timing.ClockAdvances` | returns | a 2 ms busy wait takes 2..3 ms on the SysTick clock |
| `Bench.HasMagnet` | returns | skips (no AS5600 on a bare board) |
| `Panic.CheckFailed` | panic `checkFailed` | the next boot finds that panic record, with a site |
| `Fault.BusLoad` | fault | the next boot finds a fault record (and the panic "fault") |
| `Watchdog.Fires` | watchdog | the next boot is a watchdog reset with no record |
| `Memcpy.OneKib` | returns (perf) | runs 64 samples |
| `Dwt.Counts` | returns | CYCCNT moves >= 1000 over 1000 nops (RP2350; disabled on the RP2040) |

## Wiring

None.

## Run it

```sh
python3 -B Kvasir_SDK/tools/kvasir_test.py run test_examples/build 194_device_tests_sanitize
python3 -B Kvasir_SDK/tools/kvasir_test.py run test_examples/build 194_device_tests_sanitize --filter 'Panic.*'
# or as ctests (add_example(194_device_tests DEVICE_TEST)):
cmake -DKVASIR_DEVICE_TESTS=ON test_examples/build && ctest --test-dir test_examples/build -L device -R 194
```

Without the host: `kvasir_bench.py flash ... && kvasir_bench.py wait-for ... 'TEST\|DONE'`.

## Expected log

Feather RP2350, `194_device_tests_sanitize`, flashed through the printer, no request (2026-11-01):

```
boot: test_examples(...) reset cause: coreReset
TEST|READY|n=8|seq=0
TEST|START|seq=0|n=8|of=8
TEST|PASS|0|Rollover.Wraps|6us
TEST|PASS|1|Timing.ClockAdvances|2015us
TEST|SKIPPED|2|no AS5600 on a bare board
TEST|SKIP|2|Bench.HasMagnet
TEST|RESET|3|Panic.CheckFailed|expecting panic
boot: test_examples(...) reset cause: watchdogTimer
the run before this one ended in a panic: check failed, PC=0x10005c7b, detail 0, at 3093301 us (1 since the last report)
TEST|AFTER|3|Panic.CheckFailed|pass|asExpected|panic=true|cause=checkFailed|pc=0x10005c7b|fault=false|watchdog=true
TEST|RESET|4|Fault.BusLoad|expecting fault
boot: test_examples(...) reset cause: watchdogTimer
the run before this one ended in a fault on core 0 (...): CFSR 0x00008200 HFSR 0x00000000 MMFAR 0xf0000000 BFAR 0xf0000000
  type(busFault) forced(false) info(preciseDataAccessError) address(optional(0xf0000000))
the run before this one ended in a panic: fault, PC=0x10002c75, detail 5, ...
TEST|AFTER|4|Fault.BusLoad|pass|asExpected|panic=true|cause=fault|pc=0x10002c75|fault=true|watchdog=true
TEST|RESET|5|Watchdog.Fires|expecting watchdog
boot: test_examples(...) reset cause: watchdogTimer
TEST|AFTER|5|Watchdog.Fires|pass|asExpected|panic=false|cause=assertion|pc=0x0|fault=false|watchdog=true
TEST|PERF|6|Memcpy.OneKib|n=64|min=665|mean=685|max=840|cycles
TEST|PASS|6|Memcpy.OneKib|366us
TEST|PASS|7|Dwt.Counts|35us
TEST|DONE|pass=7|fail=0|skip=1|boots=4|seq=0
```

The boot report's `type(...)` line is newer than this run: it is written here from the CFSR shown.

`watchdog=true` after the panic and the fault: the RP2350's boot-ROM reboot is a watchdog timeout too; a watchdog
test passes only without a record. On the Pico (`build_pico`): the panic and fault boots read `watchdogForce`, the
watchdog test's `watchdogTimer`, `TEST|PERF|6|Memcpy.OneKib|n=64|min=8|mean=8|max=12|us`, `TEST|SKIP|7|Dwt.Counts|
disabled`, `TEST|DONE|pass=6|fail=0|skip=2|boots=4|seq=0`. Both sanitize, `kvasir_bench.py ub`: 0.
