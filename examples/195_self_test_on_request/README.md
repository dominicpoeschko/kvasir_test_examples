# 195_self_test_on_request

An application that carries its own self-test: `Kvasir::Test::OnRequest<Config, Tests>` (Kvasir_SDK
`kvasir/Test/OnRequest.hpp`) in the Startup list runs the listed tests from the main loop when a host asks - against
the running product, no flash, no reset. Between the requests the application blinks the LED and beats every 5 s.

## What it shows

- **`OnRequest` as a Startup entry**: its MainLoop turn (`Extends`, driven by `Startup::run<Hook::MainLoop>()`) loads
  two words of `kvasir_test_request` while nothing is asked; a new request (a new seq) runs the selected tests inside
  that turn, with the lines and the run state (`kvasir_test_run`) of a test image (194). The tests must return
  (`Outcome::returns`, a static_assert): an application's panics and resets are its own. A reset in the middle of a
  test leaves it in flight; the next boot's `runtimeInit` fails it (reason `reset`) and ends the run.
- **Tests are types**: the same three could be listed in a test image (`Kvasir::Test::Runner`); a factory line runs them
  with `kvasir_test.py run --no-flash`.
- **What a self-test can catch**: `SelfTest.LedReadsBack` failed on its first board run - the GPIO input reads the
  pad through a two-flip-flop synchroniser (two clk_sys cycles, SYSCFG PROC_IN_SYNC_BYPASS: RP2040 data sheet 2.21.2,
  RP2350 data sheet 12.15.2.3), so a read right after the write sees the old level. It waits 8 nops now.
- An image that does not list `OnRequest` has none of it: nothing in it is in any other header.

| test | passes when |
|---|---|
| `SelfTest.ClockAdvances` | a 1 ms busy wait takes at least 1 ms |
| `SelfTest.LedReadsBack` | the LED pin's input follows its output, both ways |
| `SelfTest.CrcCheckValue` | `Kvasir::Crc::Crc32` of "123456789" is 0xCBF43926 |

## Wiring

None.

## Run it

```sh
python3 -B Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build 195_self_test_on_request_sanitize
python3 -B Kvasir_SDK/tools/kvasir_test.py run test_examples/build 195_self_test_on_request_sanitize --no-flash
python3 -B Kvasir_SDK/tools/kvasir_test.py run test_examples/build 195_self_test_on_request_sanitize --no-flash \
    --filter 'SelfTest.Led*'
```

## Expected log

Feather RP2350, `195_self_test_on_request_sanitize`, two requests (seq 1: all, seq 3: tests 0 and 2), 2026-11-01:

```
boot: test_examples(...) reset cause: coreReset
board: ...
SELFTEST|READY|tests=3
SELFTEST|HEARTBEAT|1
TEST|START|seq=1|n=3|of=3
TEST|PASS|0|SelfTest.ClockAdvances|1015us
TEST|PASS|1|SelfTest.LedReadsBack|9us
TEST|PASS|2|SelfTest.CrcCheckValue|19us
TEST|DONE|pass=3|fail=0|skip=0|boots=1|seq=1
SELFTEST|HEARTBEAT|2
TEST|START|seq=3|n=2|of=3
TEST|PASS|0|SelfTest.ClockAdvances|1004us
TEST|PASS|2|SelfTest.CrcCheckValue|11us
TEST|DONE|pass=2|fail=0|skip=0|boots=1|seq=3
```

Pico (`build_pico`): the same lines (`SelfTest.LedReadsBack|19us` on the first run), seq 12 with test 1 alone:
`TEST|START|seq=12|n=1|of=3`. Both sanitize, `kvasir_bench.py ub`: 0.
