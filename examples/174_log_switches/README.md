# 174_log_switches

One round every second: a log line with a counter, an enum by name, a struct logged field by field and a metric. At
boot one line names the switch this image sets, one shows the SysTick control register's set flags. The image is built
with `add_example(174_log_switches LOG_REFLECTED_STRUCTS OFF)`.

## What it shows

- **The logging switches are image-level CMake definitions**, the same in every TU of one image, never set in a header
  or per TU:
  - `USE_UC_LOG`, `KVASIR_LOG_FORMATTERS=1` (the libraries' formatters: registers, `Suppressed`, `SetupPacket`, net's
    addresses) and `UC_LOG_USE_AGLIO=0|1` - Kvasir_SDK `cmake/util.cmake`, with the log variants (debug, release_log,
    sanitize). `UC_LOG_USE_AGLIO` comes from `LOG_REFLECTED_STRUCTS ON|OFF` (default ON).
  - `REMOTE_FMT_USE_ENCHANTUM=1`, `REMOTE_FMT_USE_STYLED=1` - remote_fmt's CMakeLists (the cross build).
  - `REMOTE_FMT_USE_MP_UNITS=1` - `kvasir::log_units`, which `kvasir::devices` links.

  The `static_assert`s in `main.cpp` pin the values this image gets. Two TUs of one image with different values
  would be a silent ODR violation; remote_fmt's post-link step fails such an image ("TUs of this image disagree on
  REMOTE_FMT_USE_<X>").
- **A release TU reads only uc_log's macro front end.** Without `USE_UC_LOG`, `uc_log/uc_log.hpp` includes no
  remote_fmt, fmt, glaze, enchantum or mp-units, and no library formatter is compiled (`#error`s in `main.cpp`). The
  call sites still name their arguments (nothing is evaluated), so every value they log - `Register::Flags` too - is a
  plain type that exists without the log.
- **What OFF costs and forbids.** With `LOG_REFLECTED_STRUCTS OFF` the log variants parse no aglio/glaze (on
  02_hello_log's TU: 34.8 G -> 32.6 G instructions). A reflectable struct then has no formatter:
  `UC_LOG_I("{}", sample)` fails with "(anonymous namespace)::Sample has no remote_fmt::formatter, so it cannot be
  logged: set LOG_REFLECTED_STRUCTS ON in kvasir_executable_variants() (UC_LOG_USE_AGLIO=1), which logs a struct by its
  members if it is declared outside functions and unnamed namespaces, or specialize remote_fmt::formatter<...>". ON
  alone would not help this one: `Sample` would have to leave its unnamed namespace too (clang reads the members only of
  a type with linkage). The third way is this example's: log its fields, as the round line does.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
174_log_switches: LOG_REFLECTED_STRUCTS OFF (no aglio formatter), a round every 1s
log switches: the SysTick control flags: clksource|tickint|enable
log switches: round 0 phase idle sample round 0 offset -5 0
log switches: round 1 phase measuring sample round 1 offset -4 1
log switches: round 2 phase reporting sample round 2 offset -3 2
log switches: round 3 phase idle sample round 3 offset -2 3
```

(after the boot report line; the last number is the `round` metric, which the printer also records as a time series),
and `kvasir_bench.py ub <tree> 174_log_switches_sanitize` exit 0. On the Pico the board line names the Pico.
