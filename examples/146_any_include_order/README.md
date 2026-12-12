# 146_any_include_order

The headers of an image in any order. `uc_log/uc_log.hpp` reads the image's config header before anything else - here
`common/kvasir_config.hpp`, named by `CONFIG_HEADER` in test_examples' CMakeLists.txt and passed to every TU as
`UC_LOG_CONFIG_HEADER` by `target_configure_kvasir` - and that header holds the log backend
(`uc_log::ComBackend<Tag::User>`) and a complete log clock (`uc_log::LogClock<Tag::User>`). So this example's
`main.cpp` includes a kvasir_devices driver, the health supervisor, uc_log and the chip first and `"Board.hpp"` last,
and logs from a function defined before the chip is included. It judges itself: `ORDER|DONE|ok=..|fail=..`.

## What it shows

- **One config header per image**: the specialisations the libraries look up by `uc_log::Tag::User` live in
  `kvasir_config.hpp`, complete (the clock includes `core/Systick.hpp` or the chip's `Timer.hpp` itself), and every TU
  that logs reads it first - no "include this first" block in front of the chip. A firmware puts it at
  `src/kvasir_config.hpp` (the default `target_configure_kvasir` picks up) or names it with
  `CONFIG_HEADER <file>`; the templates have one.
- **A log line before the chip**: `earlyLine()` is defined before `chip/chip.hpp` and `Board.hpp` are included, and
  its line reaches the RTT ring the config header names.
- **What the config header said**: the log clock's tick (`1/<core clock> s`, SysTick at the core clock) and the RTT
  ring size, logged from the config header's own constants; `static_assert`s that `HW::ComBackend` is the config
  header's backend and the log clock its SysTick clock.
- **What is still order-bound**: the RP chip headers read the chip variant (`Kvasir::Chip::part`), which
  the board header states and the config header includes. A TU whose very first include is a chip header
  (`chip/chip.hpp`) fails on "no member named 'CurrentChip'" until the chip states its variant itself; any header that
  reaches `uc_log.hpp` first (every driver that logs, `uc_log.hpp` itself) is fine.
- **The rules a config header keeps**: it never includes `uc_log/uc_log.hpp`, directly or through another header (a
  named `#error` says so; uc_log's must-fail test `config_header_rejects_reentry`), and a firmware that names one must
  not specialise `ComBackend<Tag::User>` again elsewhere ("redefinition", loud).

## Wiring

None.

## Expected log

Feather RP2350, `146_any_include_order_sanitize` (2026-10-18; `kvasir_bench.py ub` = 0):

```
boot: test_examples(...) reset cause: run_low
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
146_any_include_order: the config header holds the log backend and the log clock; the headers in any order
ORDER|CONFIG|log clock 1/150000000 s a tick|rtt ring 16384 bytes
ORDER|EARLY|a log line from before chip.hpp and Board.hpp, n=1
ORDER|CHECK|log clock ticks at the core clock|ok
ORDER|CHECK|the log clock advances|ok
ORDER|DONE|ok=2|fail=0
```

Pico (RP2040), the same image for `build_pico`: `log clock 1/125000000 s a tick`, `board: Raspberry Pi Pico + W5500
(c001 breakout) (RP2040, 125 MHz, 2 MiB flash)`, `ORDER|DONE|ok=2|fail=0`, `ub` = 0.
