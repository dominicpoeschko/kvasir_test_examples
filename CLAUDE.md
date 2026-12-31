# test_examples

Self-contained Kvasir examples (`examples/NN_name/`, numbers with gaps;
some `add_example` lines build one of them a second way, `SOURCE <name>`), built like `i2c_testing` /
`rp2350_template`. Boards: **Adafruit Feather RP2350 with HSTX**, Pico 2 + W5500 (`-DEXAMPLES_BOARD=pico2_w5500`), Pico
2 W (`-DEXAMPLES_BOARD=pico2_w`), since 2026-09-06 the RP2040 Pico + W5500 (`-DEXAMPLES_BOARD=pico`) and Pico W
(`-DEXAMPLES_BOARD=pico_w`). README.md = user overview; this file = what a session needs.
`doc/pico-examples-gap-analysis.md` = coverage map and plan (section 5: chosen items, implemented 2026-09-06 - 32..43,
47..56, 59, 65, 67..72, 73..75 - and numbers left unused); 44 and 76 came later (44_frequency_counter beside 43's resus
check, 76_ws2812_gpio37 with the rp2350b tree on 2026-09-09). `doc/sdk-coverage.md`: which example shows which SDK /
chip facility, which none uses. Below, F = Feather, P = Pico.

## Rule: every feature has an example here (dominic, 2026-10-01)

A new SDK, chip-package, driver or tool feature is finished only when an example shows it (main.cpp + README.md with
"What it shows" / "Expected log", an `add_example()` line, warning-free on every board tree it applies to) and it ran
on a board where one is available. Check `doc/sdk-coverage.md`'s feature list when adding one.

Sessions add examples in parallel: test the NUMBER, not the name, right before creating the folder - `ls -d
examples/181_* 2>/dev/null || mkdir examples/181_name` (2026-10-21: `ls | tail; mkdir 180_x` in one call made a second
180 beside another lane's `180_uart_tx_timeout`, renamed at once).

**Before writing or changing an example, read [notes/conventions.md](notes/conventions.md)**; before changing or rerunning one, the notes file of its subject (below).

## Notes

- [notes/conventions.md](notes/conventions.md) - how an example is written: the board define, chip guards, durations, mp-units, driver-owned pins, `turn()`, `HW::Every`, Boot::Report, NO_DEVICES, multicore + CoreResetGuard, static_assert facts, must-fail macros, flash cells, OLED/net shapes, `NAME|DONE` lines, device ctests. Read before writing or changing any example.
- [notes/sdk-runtime.md](notes/sdk-runtime.md) - SDK runtime examples: core/port/HAL contracts (152, 153, 155), MPU and stack (96, 122, 193, 203), clean starts, CoreResetGuard, ROM reboots (127, 129, 130, 201, 202), Health, BootGuard, panics (126, 131, 141-144, 170, 177), log loss and stress (118-121, 123, 128). Read before changing or rerunning one.
- [notes/rp-chip.md](notes/rp-chip.md) - RP chip-package examples: the 2026-09-06 package additions, flash/XIP/RAM images (102, 111, 197, 200), BOOT_INFO, boot locks, TBYB, sealOf, BOOT_DIAGNOSTIC (134, 198, 199), DMA sniffer (95), PIO, PWM (05, 138, 184, 185), UART (77, 106, 117), GPIO pin levels (216). Read before changing or rerunning one.
- [notes/rp-clocks.md](notes/rp-clocks.md) - XOSC, chip identity, SRAM banks (191, 147, 192), clock checks (204, 205), flash-operation records and busy boot (206, 211). Read before changing or rerunning one.
- [notes/toolchain.md](notes/toolchain.md) - mp-units patch, optional gfx/net, gcc trees, the checks after every LLVM port (93, 109, 110, 113, 133), link layout and coverage (114, 115), selftest variant, cycle costs, register printing (94, 108, 16). Read when a build or link fails, or after an LLVM port or compiler change.
- [notes/devices.md](notes/devices.md) - driver and library examples: queued SPI polled path (196), e-paper recovery (139), display test modules (79), I2C bridges (171, 172), UNI/O EEPROM (140), aglio (116), the Kvasir probe bench and its libraries (229-232). Read before changing or rerunning one.

A new example's record goes to the end of the fitting section of the fitting notes file, dated and short; a rule for every example to notes/conventions.md.

## Layout

- `common/Board.hpp`: `#include EXAMPLES_BOARD_HEADER` (the one board define CMake sets), then the board contract
  (`BoardDescription` concept on HW::Board, `Pin::RequiredPins`: a board header lacking a name fails on that line);
  HW::PinConfigBase, StackProtector / FaultHandler aliases.
- `common/boards/*.hpp`: each defines HW::Board (chip, Kvasir::Chip::part, comes from the package)
  ({I2c,Uart,Spi,EthSpi}Instance, Wifi, FlashBytes, crystalHz), *then* includes HWConfigCommon.hpp, then the HW::Pin::*
  table (HW::Gpio<N>) and static_asserts of board facts the chip package can check (GPOUT pin, PWM slices,
  I2C/UART/SPI pins, ADC channels, one IRQ group for the encoder). Pin::LinkPins = the link's eth_*/wl_* pins for
  Net.hpp. FeatherRp2350, Pico2W5500, Pico2W; Pico / PicoW are the RP2040 twins of the last two; Rp2350bGeneric is no
  product board but the only 48-GPIO chip here. `common/boards/pinmaps/`: shared pin tables (Pico family, c001
  breakout).
- `common/HWConfigCommon.hpp`: clockSpeedValue (150 / 125 MHz from isRp2040(Chip::part)), crystalSpeed =
  Board::crystalHz, RTT log backend (per-core variant under KVASIR_MULTICORE), SystickClock + TimerClock (tickClockHz
  read from the Provides list by hzOf<ClkRef>()), ClockSettings = DefaultClockSettings::Settings<>, HW::Gpio<N>,
  HW::PinFacts.
- `common/Net.hpp`: Clock, HW::NetLink = Link<Board::Wifi, Pin::LinkPins, Board> (::SpiConfig, ::PinConfig, ::Spi,
  ::Eth: W5500 over SPIQueued or the CYW43 PIO SPI), aliases NetPinConfig / Spi / Eth / Dma / NetSizing / NetCfg,
  bringUpLink() (the radio joins the network stored on the board: `common/WifiNetwork.hpp`, never a build option), LinkLed, logAddresses().
- `common/Entropy.hpp`: HW::harvestEntropy() from the TRNG (HW::Trng must be in the Startup list); the ROSC stand-in
  under defined(KVASIR_CHIP_RP2040) has the same next64() shape.
- `common/Units.hpp`: mp-units aliases (Volt, Celsius, Pascal, Lux, Metre, ...) and the chip's own conversions: ADC
  volts/temperature with static_asserts, HW::Adc::TempChannel / channelOf(pin) / fraction() (06, 18, 24, 25, 29, 31),
  InvenSense scales (48, 54), barometric altitude (47, 54). The device package (Kvasir::Units) reports integral sensor
  quantities; this file owns the floats derived from them. Host-tested in `tests/` (cmake -S tests -B build_host;
  `just test`).
- `common/Buses.hpp` shared I2C / SPI / ADC configs of the device examples; `common/Oled.hpp` the OLED (Ssd1315
  description + gfx::MonoFrame) for 17, 18, 20, 30; `common/Periodic.hpp` HW::Every<Clock> ("once per period" on a
  clock, the loop's timers); `common/AdcChannels.hpp` a pin's ADC channel, HW::Adc::TempChannel;
  `common/AssertMessage.hpp` the P2741 helper (a static_assert message that prints the offending value).
- `examples/NN_name/main.cpp`: PinConfig, driver configs, Startup list, main(). `examples/NN_name/README.md`: what it shows, wiring,
  expected log ("## Expected log" for the log alone, "## Expected" when there is a display / USB / LED / terminal
  outcome too).
- `CMakeLists.txt`: `add_example(name [GFX] [NET] [NO_DEVICES] [RAM_ONLY] [RP2350_ONLY] [RP2040_ONLY] [RP2350B_ONLY]
  [LIBRARIES ...] [CORE1_STACK_SIZE n] [MIN_STACK_SIZE n] [VARIANTS v...])` -> `kvasir_executable_variants(name ...
  OUT_TARGETS)` = `name_{debug,release,release_log,sanitize}` (VARIANTS: only those, 165_variant_policy; keywords via
  kvasir_forward_arguments, 2026-10-19), umbrella targets <name> and all_<variant>. GFX links gfx::gfx (library,
  mcufont decoder, display drivers) + -fconstexpr-steps; the net stack comes with kvasir::devices; RP2350B_ONLY keeps an example out of every
  tree but rp2350b.
- `doc/pico-examples-gap-analysis.md` coverage table + four-phase plan; `doc/sdk-coverage.md` example per SDK / chip
  facility and the unused ones; `doc/kvasir-second-pass-review.md` the 2026-09-14 second review (bugs, package names
  gained, C++26 features probed and rejected under the project's flags).
- `examples/13_ws2812_neopixel/ColorWheel.hpp`, `examples/22_pio_blink/HalfPeriod.hpp`: the blocks 76 shares with 13
  and 22 (`ws2812::`, `pioblink::`), included by relative path.
- `devcycle.sh <ex> [variant]`: flash + restart the log printer for one example (default release_log); builds the
  printer if the tree lacks it, J-Link device name from the tree's chip package; `--dry-run` prints what it would do (`DRY_RUN=1` is ignored: it flashes).
  `readlog.sh <ex> [lines]`: flush and show its log (warns when no printer ran).
  In a tree on a Kvasir debug probe (`just set-probe usb|net|host:<addr>`, back with `jlink`; `debug_probe=usb` for
  one call is applied to a tree that exists too, `reconfigure` keeps the probe; kvasir-bench/trees.md)
  both scripts hand over to kvasir_bench (`kvasir-probe.sh`): `cycle` flashes through the target's printer, which
  stays, `readlog` reads its history - nothing is killed
  (2026-12-06; simulated probe only, no board run yet).
- `scripts/probe_printer.sh start TREE TARGET PRINTER ARGS...` / `stop|kill TREE TARGET`: a printer for one example through a Kvasir probe
  (`--backend probe`, the target's `.printer_args` without `--probe`), headless, in `rtt_log/<target>` where kvasir_bench
  looks (2026-12-05; notes/devices.md).
- `scripts/{configure,build}.sh`: the cmake lines with the justfile's variables and defaults, for the container and CI
  (.github/workflows/build.yml: six boards, release_log, warning-free); scripts/container.sh the dev container.
- **Remote since 2026-12-12** (dominic): `origin` = github.com/dominicpoeschko/kvasir_test_examples (public since 2026-12-31), local
  `master` tracks its `master` and sits on it since 2026-12-27 (root commit "init" = the tree of old local 692fac3; the
  60 commits before it: local branch `local-history-before-github`, never pushed). build.yml triggers there on a push to master and weekly (before: `act` only). Its cross-repo layer findings (an example using a chip's `Detail::` name) show only in the root `just
  layers` - run it after an example reaches into a package; propose no CI job here.

## Build, flash, log

```bash
just build-variant release_log      # or all_debug / all_release / all_sanitize
just build 14_multicore             # one example, four variants
just cycle 14_multicore && sleep 5 && just readlog 14_multicore 80
just board=pico2w build-all         # a different board - see `just boards`
just sizes                          # flash / RAM per release executable
just test                           # the host test (tests/, build_host)
just format-check                   # what the checked-in .clang-format would rewrite
just warnings-audit                 # which SDK -Wno- flags the examples need (slow)
```

`just` owns the configure line incl. the per-board asymmetry below (`just` alone prints the current board and tree).
By hand, Feather:

```bash
env CC=clang CXX=clang++ cmake -S . -B build \
    -DKVASIR_ROOT=~/repos/kvasir_work/Kvasir_SDK \
    -DCHIP_ROOT=~/repos/kvasir_work/chip_rp2350 \
    -DEXAMPLES_BOARD=feather_rp2350 \
    -DUSE_FORCE_FETCH=ON
cmake --build build --target all_release_log -j
```

Since 2026-11-02 CMakeLists.txt finds the SDK, the chip and kvasir_devices itself once the board is known
(`kvasir_locate`: variable, else sibling, else fetched - a lone clone configures; `just` passes the roots only when
the siblings are there). RP2040 boards must still **omit** `-DCHIP_ROOT` (and their locate ignores `$CHIP_ROOT`, the
RP2350 package; `$CHIP_ROOT_RP2040` counts): a passed one builds a Pico against RP2350 headers.
 Every executable builds warning-free (`-Weverything -pedantic-errors`) on all six trees: `build/` F, `build_pico2/`
Pico 2 + W5500, `build_pico2w/` Pico 2 W (+ the four radio-only wifi_* examples; `-DEXAMPLES_BOARD=pico2_w`; its
network: README "The radio's network", `just board=pico2w wifi-settings`), `build_pico/` P + W5500 (`-DEXAMPLES_BOARD=pico`: without the `RP2350_ONLY` ones,
16 on 2026-11-03), `build_picow/` Pico W (`-DEXAMPLES_BOARD=pico_w`), `build_rp2350b/`
(`-DEXAMPLES_BOARD=rp2350b`, added 2026-09-09): a bare 80-pin RP2350B, the only tree whose `Chip::part` is `RP2350B`
(CMakeLists.txt sets chip_rp2350's `KVASIR_RP2350_MPU=RP2350B`; since 2026-10-18 the package, not the board header,
defines `Chip::part`), so the only one where a GPIO above 29 compiles (`Io.hpp`'s `isValidPinLocation` checks
`ChipTraits<Chip::part>::pinCount`). For 76_ws2812_gpio37 and anything needing upper pins; invented board header, ADC
pins 40..43 (the B variant's channels). A tree's executables: `grep -c '^build flash_' <tree>/build.ninja` - what its
last configure saw (2026-11-03: F 778, Pico 2 766, Pico 2 W 778, P 730, Pico W 730, rp2350b 770; the 252..264 of
2026-09-21 are history). `release` has no logging, but a variable used only in a log line needs no `[[maybe_unused]]`
(uc_log's no-log macro references its arguments).

- **`build-one` / `build-all` take `matrix=full|quick`** (2026-10-03): `full` (default here) = all four variants;
  `quick` = only `sanitize` unless board is feather or pico. Root `just build` passes `quick`, `just build full`
  `full`; the full matrix runs once, at the very end, with dominic (root CLAUDE.md, "Test on a small subset"); per change build
  the trees and variants it touches.

## Hardware facts (Adafruit pinout page)

LED GPIO7, NeoPixel GPIO21, I2C1 SDA/SCL GPIO2/3 (STEMMA QT), UART0 TX/RX GPIO0/1, SPI0 SCK/MOSI/MISO GPIO22/23/20,
A0..A3 GPIO26..29, D5 GPIO5 (button to GND for 03/04), encoder on D9/D10/D11, 1-Wire on D6, W5500 CS on D25 and RST on
D24. Debug over the JST-SH SWD connector. Pico 2 + W5500 pins: boards/Pico2W5500.hpp
(from wiznet_playground's HWConfig).

- **No W5500 answers on the Feather** (2026-10-24, clang-tidy round 2 A4): `28_net_tcp_echo_sanitize` logs `w5500 raw:
  no chip answers (VERSIONR 0x00, wants 0x04) - retrying`, never gets an address; an F run of a net example only shows
  the image boots (ub 0); net stack behaviour = the host tests (kvasir_devices `test/net`, `test/net_fuzz`).
- **The Pico 2 W (`build_pico2w`) carries no I2C chain now** (taken off by 2026-12-22, root board table). With
  i2c_testing's chain on GP20 (SDA) / GP21 (SCL): 42_clock_gpout and 92_pio_foreign_pad drive `Pin::clk_out` = GP21
  (the pinmap's GPOUT0), 79_spi_display_pack GP16-20 (backlight GP20) - push-pull into it; unplug it for those.
- **The Pico 2 + W5500 board is a Kvasir probe now: never flash it** (root CLAUDE.md, "Boards and probes"). 26 and 28
  ran there 2026-11-03 (link up + SNTP; 4 echo clients byte-exact; UB 0). On the isolated net mDNS answers, but the
  host resolver asks the home LAN (`wiznet_playground/scripts/mdns_query.py`'s `query(name, iface_ip='10.42.0.1')`).
