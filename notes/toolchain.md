# Build dependencies, compilers and runtime-library checks

## Fetched and optional dependencies

mp-units: fetched, not a sibling - top-level CMakeLists.txt pins v2.5.0 by FetchContent, links `mp-units::mp-units`
into every example, freestanding (`MP_UNITS_API_FREESTANDING=ON`, forces `MP_UNITS_API_CONTRACTS=NONE`), headers as
SYSTEM includes (`-Weverything` stays off it). `mp-units.patch` guards the `std::hash<fixed_wstring>` specialisation in
`ext/fixed_string.h`: the SDK's libc++ is built with `_LIBCPP_HAS_WIDE_CHARACTERS=0`, no `std::char_traits<wchar_t>`,
so upstream's workaround (`std::basic_string_view<wchar_t>` instead of `std::wstring_view`) is not enough - hard error
without the patch. mp-units' `pow()` for quantities is hosted-only: Units.hpp's barometric formula takes the
dimensionless ratio through `std::pow`.

`gfx` is an optional sibling (since 2026-09-09): a missing one is no configure error - `add_example(... GFX)` returns
early (like `RP2350_ONLY` on RP2040) and configure prints what it left out; without it a tree loses 17, 18, 20 and 30.
`just configure` passes `-DGFX_ROOT` only when the path holds a CMakeLists.txt: a cached nonexistent path makes `just`'s
`guard` wipe the tree on every call. The network stack is no sibling of its own since 2026-11-23 (plans/net_into_devices):
it is part of kvasir_devices, found or fetched with it, so the net examples (26..31, 59, 73..75, 220) are always built.

## gcc trees

- **gcc builds** (2026-10-06): `just compiler=gcc build-all`, trees `build_gcc`, `build_pico_gcc`, ...; run on both
  boards that day (111, 102, 25/70, 15, 110 in sanitize, 0 UB). Details: `kvasir-build` skill.
- **gcc `-Wredundant-decls` on `kvasir_announced_reset_time_us` in every example** (seen 2026-10-12 in build_gcc: 98,
  126, the new ones): Kvasir_SDK `Runtime/AnnouncedReset.hpp` and uc_log `detail/LossLedger.hpp` both declared it.
  Fixed that day (one guarded declaration, kvasir-build); build_gcc and build_pico_gcc silent again.

## After every LLVM port: the runtime-library checks

- **93_soft_float_check** (2026-10-03): `SOFTFP|DONE|ok=1600|fail=0` on both chips; failed 360 compares on F with the
  broken compiler-rt of 2026-10-02 (no `COMPILER_RT_ARMHF_TARGET`). Run on an M33 and an M0+ board after every LLVM
  port.
- **109_division_check** (2026-10-05): `DIV|DONE|ok=3240|fail=0` on both chips - RP2350's `__udivmoddi4` on `UDIV`
  (Kvasir_SDK `lib/compiler-rt/builtins/kvasir/`), RP2040's hardware-divider wrappers. Run on M33 + M0+ after every
  LLVM port, with 93.
- **110_memory_check: memcpy/memmove/memset and `__aeabi_mem*`** (2026-10-06): `MEM|DONE|ok=22140|fail=0` on both
  chips; found the first bug of the RP2040's assembly (`Kvasir_SDK/lib/libc/kvasir/arm/memory_v6m.S`, an overlapping
  memmove copied last byte first). Run on an M0+ after every change there and every LLVM port; 108 has the cycles.
- **113_libc_link_check links every llvm-libc entrypoint `libc.cmake` switches on** (2026-10-08, plans/atfe_ideas/08):
  generated `libc_link_probe.S` (Kvasir_SDK `cmake/tools/libc_link_probe.py`, only `CLIB=llvm`) references all 245, so
  a source switched on without its object fails THIS link; `HEAP_SIZE 2k` (add_example's new pass-through) for strdup /
  aligned_alloc / free. `LIBC|DONE|entrypoints=245|ok=9|fail=0` F in clang sanitize + release_log and gcc_llvm
  sanitize, 0 UB. Before the fix it failed on errno and strsignal in both linkers.
- **133_dcp_double: RP2350 doubles on the DCP** (2026-10-12): chip_rp2350 wraps the runtime's double functions with
  pico-sdk's DCP routines (`src/chip/dcp_double.S`, on by default, `-DKVASIR_RP2350_DCP=OFF` reverts; dominic chose
  "on"). 133 checks each against `__real_<name>`, the cycles, a 13 µs interrupt using the DCP mid-sequence, core 1:
  `DCP|DONE|ok=25|fail=0` F, clang + gcc sanitize and clang release_log, 0 UB. The DCP flushes subnormals to zero
  (datasheet 3.6.2), so **93's compares expect the flush when `KVASIR_RP2350_DCP` is defined** (1600/0 both trees). In
  the gcc tree 133 found **libgcc 16.2.0's dadd/dsub misrounding** sums of operands 32 binades apart (`DCP|REFERENCE`
  lines, exact integer check) - the DCP is right. Its first ISR check read the engaged flag with `mrc` (RCMP), which
  clears it: use `mrc2` (PCMP).

## Link layout and coverage

- **114_load_view: a section no list names is flashed** (2026-10-08, plans/atfe_ideas/06): its fragment
  (`load_view.ld`, `INSERT AFTER .data`) puts `.load_view_check` after `.data`'s load image; `LOADVIEW|DONE|ok=3|fail=0`
  F from the hex. clang only - GNU ld's INSERT beside the chip's -T script fails (".data not found for insert").
- **115_coverage: source coverage read live** (2026-10-08, plans/atfe_ideas/04): `add_example(... COVERAGE)` adds
  `<name>_coverage` (clang only), covered by the per-variant loop; `Kvasir::Coverage` in every variant's Startup list
  (empty outside coverage). `kvasir_bench.py coverage build 115_coverage_coverage`: `rare()` uncovered, covered after a
  `req_write` of `requested` through the printer - no reset. Run on F; P builds it. RP2040 image did not link from the
  naked reset entry (2026-10-09) to 2026-10-25 (check_reset_entry: clang instruments even a naked function, a counter
  increment before `cpsid i`); fix `KVASIR_NO_PROFILE` on ResetISR/resetBody (step 148 P1); both boards that day: 73.58 %
  / 66.67 % functions, 96.23 % / 100 % after `requested` (README). **Red on P again since 2026-10-25 ~12:00Z** (last
  green 11:48Z, build b89a857c; step 148 identity review 2): after the flash the board reboots into J-Link's boot-ROM
  park, then every connect says "Failed to power up DAP" (-261) - twice, two sessions; F passes. `tools/rp2040_rescue.py
  261009703 rescue` + any other image brings it back. **Cause (2026-10-25): `.data`'s load address followed
  `__llvm_prf_names` unaligned** (0x10036e79): the reset path's `__aeabi_memcpy8` faults on the M0+; green or red by
  the names' length only. Fixed in Kvasir_SDK common_flash.ld (`ALIGN(8)` + ASSERT): P and F 73.58 % -> 96.23 % again
  (kvasir-bench "Coverage").

## Variants, cycle costs and register printing

- **94_selftest_variant shows `KVASIR_SELFTEST`** (2026-10-03): evaluated in `debug` only (`SELFTEST_VARIANT` of
  kvasir_executable_variants, so every example has it); `SELFTEST|DONE|compile_time_selftests=1` in debug, `=0` in
  release_log/sanitize.
- **108_runtime_cost, the cycle-count instrument** (2026-10-05, kvasir_work plans/binary_quality): `COST|<what>|
  cycles=N.t` for memcpy/memset/memmove at 1..1024 bytes, atomics, division, float/double, `Clock::now()`,
  `Every::due()`, a queue round trip, a log line; `COST|DONE|lines=46` (since 2026-10-06 with `Every32<milli>` and
  `Queue<100> push 1 + pop 1`, a non-power-of-two queue). `Clock::now()` (SysTick on the processor clock) is the cycle
  counter on both cores. Numbers from `release_log` with a printer running (a line hitting a full RTT buffer is dropped
  and measures cheaper). Trap: an `std::atomic` only ever READ is folded to a constant by LTO (load 0.0 on the M0+) -
  store a run-time value once.
- **16_utilities logs a whole register** (since 2026-10-06, `UC_LOG_I("{}", SYSTICK::Registers<>::CSR{})`):
  `kvasir/Register/RegisterFmt.hpp`'s table-driven formatter (plans/binary_quality); one line per field, enumerated
  ones by value name; needs `<core_peripherals/SYSTICK.hpp>` and `<kvasir/Register/RegisterFmt.hpp>`.
- **16_utilities' `constinit` StaticMap `eventsSeen`** (2026-11-06, the SDK's constinit StaticVector, 9d2c757): 28 B
  in .bss, no `.init_array` (clang and gcc, objects built `-fno-lto` from the trees' commands). Pico 2 + W5500
  (`JLINK_PROBE=EDU`, build_pico2) sanitize, ub 0. Its queue had never overflowed (one skipped turn in seven leaves two
  events: the RateLimiter line never fired, the README's "overflowed at tick 63" was never seen); since the same day
  the consumer stalls ticks 41..70 of each hundred: overflows 48, 59 (+10), 148, 248, 348, 548 (+47), `taken 69 ticks
  7 buttons` at tick 100. The 1 s repeat window ends exactly on a tick, so its second line is tick 58 or 59.
- **87_control_filters runs the fixed-point Pid beside the float one** (2026-11-07, Kvasir_SDK Pid.hpp
  `Pid<std::int32_t, std::milli, std::chrono::milliseconds>`): both loops proven at compile time
  (`CONSTEXPR_STEPS 4194304`), `ok=9`; `CONTROL|COST` = one update with dt in SysTick ticks, 108's method. Pico 2 W
  (`build_pico2w`, Base Black): sanitize ok=9, ub 0, float 270.0 / integer 293.7 cycles; release_log float 129.0 /
  integer 274.1 (the M33's FPU and UDIV). Owed: an RP2040 run (no Pico on a probe since 2026-11-03), where the
  integer one is the cheap one (M0+ model: plans/pid_fixed_point).

