# 188_two_translation_units

An image built from two translation units. `main.cpp` is the main TU: it alone includes the Startup header (here
`kvasir/StartUp/SecondaryCore.hpp`, which brings `kvasir/StartUp/StartUp.hpp`), and it includes it BEFORE the board and
chip headers. `second.cpp` includes the board header (with it `chip/chip.hpp`) and every driver (`chip/drivers.hpp`), and
links next to it. Both cores call into the second TU. The example judges itself: `TWO|CHECK|...` lines, then
`TWO|DONE|ok=..|fail=..`.

## What it shows

- **The one-TU rule** (Kvasir_SDK `src/kvasir/Port/README.md`, "Translation units"): `kvasir/StartUp/StartUp.hpp` (or
  `SecondaryCore.hpp`) is the header of the TU with `main()` - it ends with the runtime-library stand-ins
  (`StartUp/Runtime/All.hpp`: strong libc, AEABI, libatomic and C++ runtime definitions). `chip/chip.hpp`,
  `chip/drivers.hpp`, the board header and every other SDK header may be in as many TUs as the image wants. A second TU
  with the Startup header fails the link on the guard All.hpp defines: lld says `duplicate symbol:
  kvasir_StartUp_hpp_is_included_by_two_TUs_of_one_image`, GNU ld `multiple definition of ...` (the chip conformance
  trees' ctest `<chip>_conformance_two_main_tus` proves it on every chip).
- **Any include order**: the SDK's Startup header first, the chip after it. The chip's hooks (FirstInitStep, the
  interrupt traits of the fault handler and of the NVIC clear-all, the RP2040's `Port::CrossCoreLock` under
  KVASIR_MULTICORE) are looked up late (`Port::LateT`), so they may be defined below it.
- **The chip's per-image data is one copy**: the RP2350's IMAGE_DEF block and the RP2040's `.boot2` words are `inline`
  variables in `chip/StartUp.hpp`; `second.cpp` sees them at the address `main.cpp` sees.
- **Both cores in the second TU**: core 1 (started by the SecondaryCore entry) and core 0 each add 100 000 to one
  `std::atomic` that lives in `second.cpp`. On the RP2040 each add is a call into the libatomic stand-in the main TU
  defines, under the cross-core lock: no update is lost (200 000).
- **The loop in the second TU**: every 500 ms main calls `second.cpp` to toggle the LED and log a line there (the line
  carries the second TU's module `second`); four rounds are judged.
- **`add_example(... EXTRA_SOURCES second.cpp)`** in test_examples' CMakeLists.txt: more TUs of one image, next to
  main.cpp in the example's folder. The post-link chain (catalog of the image's objects, check_ram_funcs, the size
  table) takes them as it takes one.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py
python3 $K flash test_examples/build 188_two_translation_units_sanitize        # Feather RP2350 (Base Black)
python3 $K wait-for test_examples/build 188_two_translation_units_sanitize 'TWO\|DONE' --timeout 30
python3 $K ub test_examples/build 188_two_translation_units_sanitize
```

The same with `test_examples/build_pico` on the Pico (EDU). No wiring.

## Expected log

From `188_two_translation_units_sanitize` on the Feather RP2350 (2026-10-24, step 137 P4; `kvasir_bench.py ub` = 0):

```
boot: test_examples(0.3.0+3cf0f7d.dirty 2026-10-24 03:02:00 188_two_translation_units_sanitize/size Clang-23.1.3) reset cause: core_reset
TWO|core 1 adds 100000 to the second TU's counter
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
188_two_translation_units: main TU + second.cpp, core 1 running: true
TWO|CHECK|core 1 ran its part in the second TU|ok
TWO|counter 200000 (expected 200000)
TWO|CHECK|no add of the two cores was lost|ok
TWO|per-image data at 0x10000110 here, 0x10000110 in the second TU
TWO|CHECK|one copy of the chip's per-image data|ok
TWO|second TU|round 1|on core 0
TWO|second TU|round 2|on core 0
TWO|second TU|round 3|on core 0
TWO|second TU|round 4|on core 0
TWO|CHECK|four rounds through the second TU (LED toggles, its log line, its answer)|ok
TWO|DONE|ok=4|fail=0
```

On the Pico (RP2040, same day, `ub` = 0) the same lines; the per-image data is `.boot2` at `0x10000000`, and the two
cores' adds take ~92 ms instead of ~15 ms (each one a locked libatomic call).
