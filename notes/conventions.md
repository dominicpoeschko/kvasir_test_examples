# How an example is written

## Board and chip differences

Since 2026-09-14 the only board-specific compile define is `EXAMPLES_BOARD_HEADER` (2026-12-22: `WIFI_SSID` /
`WIFI_PASSPHRASE` are gone, the network is in the board's flash: "Shared shapes"). Chip, flash size, radio-or-not are constexpr (`Kvasir::Chip::part` - from the
chip package's `KVASIR_CHIP_*` macros since 2026-10-18 -, `HW::Board::FlashBytes`, `HW::Board::Wifi`); a header that
must not be included on the other chip is guarded with `#if defined(KVASIR_CHIP_RP2040)` (67/68's `Kvasir::Rtc` vs the
always-on timer, Entropy.hpp's ROSC stand-in, 44's RP2350-only clock sources). The CMake *variables*
`EXAMPLES_CHIP_RP2040` / `EXAMPLES_BOARD_WIFI` still select CHIP_ROOT and a tree's examples (`add_example(...
RP2350_ONLY)` drops one from RP2040 trees). Examples run on the Pico (P) too since 2026-10-03 (93, 126, 152:
toolchain.md, sdk-runtime.md; corrected 2026-11-03: "nothing has run on RP2040 hardware yet" predates them).

- `common/HWConfigCommon.hpp` and `common/Board.hpp` are the reference shape (board header = board constants, chip
  package = chip, Board.hpp = contract); i2c_testing, rp2350_template, wiznet_playground copy from here, not back.

## Time and physical quantities

- **A length of time is a `std::chrono` duration, never a bare number.** remote_fmt prints a duration (and time_point)
  with its unit: `"{}", drawTime` -> `690us`; no format string names a unit. A duration crossing an atomic goes through
  the rep of a 32-bit duration type and back (23, 68) - a 64-bit atomic is not lock-free on either core.
- **Every other derived physical quantity is mp-units** (`common/Units.hpp`): ADC volts, degrees, pascals, lux,
  m/s^2. Driver configuration constants (`clockSpeed`, `baudRate`, `sampleRate`, `frequency`) stay plain integers
  (non-type template arguments of the packages). `Kvasir::Units` gives integral sensor quantities (centi-degrees,
  accelerometer counts) that print with their unit; `common/Units.hpp` owns ADC conversions and derived floats.
  remote_fmt has no formatter for a float quantity: such a log site ends in `numerical_value_in(unit)` and the format
  string names the unit - the one place a number leaves the type system.

## Pins, drivers and the main loop

- A pin a driver owns (UART TX/RX, PWM output, ADC input, I2C SDA/SCL, SPI, the NeoPixel) is configured by the driver,
  **not** in the PinConfig; two providers of one GPIO is a Startup build error.
- Drivers needing a loop turn have `turn()` (I2C bus, WS2812): a hand loop calls it every iteration, beside
  `Startup::runChipEntries<Kvasir::Hook::MainLoop>()` (13); under `Startup::run<Kvasir::Hook::MainLoop>()` the loop
  turns them, no hand call (next entries). ISR-to-loop data goes through `std::atomic<uint32_t>` or
  `Kvasir::Atomic::Queue`.
- Every `main()` starts with `HW::logBoardBanner()`; periodic loop = `HW::Every<Clock>` (`due()` catches up,
  `skipTo(now)` restarts after a stall; 01 and 02 keep the explicit loop, they teach it); LED-only pin config
  `HW::LedPinConfig`; bus configs from `common/Buses.hpp` (`HW::I2cBus`, `HW::SpiStack`, `HW::AdcConfig`), OLED from
  `common/Oled.hpp`; net examples use `HW::startNode()` + `HW::LinkWatcher` and list `HW::LedPinConfig` themselves
  (`HW::NetPinConfig` owns link pins only). A hardware wait always has a deadline and a `UC_LOG_W` on expiry; a
  `UC_LOG_C` guard skips what depends on it (log compiled out in `release`, the skip not).
- **On `Startup::run<Kvasir::Hook::MainLoop>()` call no turn() by hand** (82): `StackProtector`, queued I2C/SPI
  masters, WS2812, `TaskQueue`, `DcsPanel` declare `Extends` - a hand call runs them twice a turn.
- **A component's loop step is `turn()` since 2026-10-19** (refactor 4.8): `I2c::turn()`, `Spi::turn()`,
  `NeoPixel::turn()`, `Panel::turn()`, `StackProtector::turn()`, `Runtime::Guard::turn()` (was `handler()`/`poll()`). A
  supervisor listed as `Kvasir::Health::Service<>` + the `SupervisorFor<Tag::User>` binding needs no hand `service()`;
  a hand-driven component is declared `Startup::DrivenByHand<...>`: 167_loop_turns (F ok=6, P owed). Since 70a (same
  day) every object step is `turn()` too (I2C `Device`/`Bus`/`DeviceSet`/`PowerRail`, `Ssd1680`, OLED panels,
  `Bus::turnOf<D>()`); only `Button::handler(callback)` (event delivery) keeps the name.
- DMA configs state `isrPriority` explicitly; the driver's default is 0, the highest.
- **DMA transfers name a `Kvasir::DMA::ChannelConfig` since 2026-10-19** (refactor 5.15): `Dma::start<Ch, Cfg>(...)`;
  12_dma_memcpy shows it (its `Copy` config does not sniff, so its CTRL word lost `sniff_en`), 138 spells `.sniff =
  true`. A driver over one PIO state machine derives from `Kvasir::Pio::StartupOf<Sm>`: 36_pio_uart_tx (`PioUartTx`,
  new "TX machine: pc ..., PINCTRL ..." line; copy the PINCTRL value from the first board run). Runs owed.
- PIO state machine writes sm_restart / clkdiv_restart / sm_enable in runtimeInit(), not a literal init step: four
  machines' writes to one CTRL field would be one step with four values, which Startup refuses (40_pio_squarewave).

## Includes and the Startup list

- **Boot report in every Startup list since 2026-10-19** (refactor 4.3): `Kvasir::Boot::Report<>` right after
  `HW::ComBackend` (after a BootGuard: 97, 144), so the boot line precedes main and the banner; `Board.hpp` includes
  `kvasir/Runtime/BootReport.hpp`. A main reading `lastPanic.load()` / `takeLastPanic()` / `takePrevious()` itself
  lists `Kvasir::Boot::ReportInMain` instead (80, 96, 101, 122, 135, 136, 149, 157-159) and keeps its own `logBoot`.
  Without either a new example does not compile (`BootReportListed`). An Expected log quotes the boot line before
  `board: ...`. The entry itself: 164_runtime_standard.
- **173_lean_chip_header, `add_example(... NO_DEVICES)`** (2026-10-20, refactor 6.1): `chip/chip.hpp` = chip core
  without drivers; examples and `common/` include drivers by name (`chip/rp_common/UART.hpp`, ...);
  `common/HWConfigCommon.hpp` includes `chip/rp_common/usb.hpp` and defines `HW::UsbBackend` only under
  `__has_include(<kvasir/Devices/USB/Device.hpp>)`. NO_DEVICES drops the blanket `kvasir::devices mp-units::mp-units`
  link; 173 #errors if either is on the include path. Board run owed (F + P).
- **A new example needs its row in README.md** (2026-12-23): the tables are written by hand,
  `scripts/check_examples_index.py` (ctest `examples_index`) fails for an example without a row, a row without a
  folder, a wrong number and a dead relative link in README.md or doc/*.md. Run it directly: `python3 -B
  scripts/check_examples_index.py`, no build needed.

## Multicore examples

- `14_multicore` is the reference multicore build (84, 126, 128, 129, 130, 192, 200 too): CORE1_STACK_SIZE 8k, `Clock = HW::TimerClock`, Core1FaultHandler with a
  2 KB reserve, `SecondaryCore` last in the Startup list.
- **CoreResetGuard is on by default in every example that starts core 1** (2026-10-11, dominic): 14, 84, 126, 128 (+
  its multicore variants), 129, 130 - `SecondaryCore` arms it, 129/130 no longer list it. Opt out:
  `Kvasir::Startup::NoCoreResetGuard` in the SecondaryCore's list. Single-core examples byte-identical (01, 127 checked
  in build, build_pico, build_gcc, build_pico_gcc).

## Compile-time facts and must-fail checks

- **A fact the code depends on is a `static_assert`, not a comment** (2026-09-14 review, `doc/kvasir-idiom-review.md`):
  buffer sized from its text, wait derived from the baud rate, counter window vs its 16-bit limit, DHCP pool inside
  its subnet, check value the constexpr software CRC can prove. Compile-time tables (gamma ramps, colour wheels, PIO
  half periods) are constexpr arrays; parsers of `__DATE__` or hex vectors `consteval`. A period is a named `constexpr`
  duration logged as `{}`, never restated as text ("every 5 s"). No reaching into a driver's `detail::` or underscore
  members; public spellings gained for that: `Kvasir::Io::pinNumber(pin)`, `Uart::receive()`, `PWM::Slice`,
  `Adc::readOnce<Channel>()` (checked against the config), `Kvasir::Flash::XipBase / SectorSize / PageSize`,
  `Kvasir::Clocks::PllSys`, `Picobin::firstSector()`. ADC temperature channel = `HW::Adc::TempChannel` (4 on the A
  parts, 8 on the RP2350B), never a literal.
- static_assert messages with values: `static_assert(cond, HW::msg("A0 is ADC channel ", ch, ", expected 0"))`
  (`common/AssertMessage.hpp`, P2741, consteval; string_views, literals, integers).
- **What must NOT compile stays in the example behind its own macro** (85 `EXAMPLE85_*`, 88 `EXAMPLE88_*`), compiler
  message quoted: take the `main.cpp` entry of the tree's `compile_commands.json`, drop `-o/-c/-MD/-MF/-MT`, add
  `-fsyntax-only -D<name>`. Never name it like a header identifier: `-DNONE` broke chip_rp2350's `picobin.hpp` (`NONE`
  is a constant there).
- `apply(read(field))` returns a register value type: compare / compute on
  `static_cast<std::uint32_t>(apply(read(f)))` (85, 88's `valueOf()`); returned from a `std::uint32_t` function it
  converts implicitly.
- **100_named_diagnostics** (plan 09): named compile errors, `EXAMPLE100_*` macros, messages in its README;
  85_register_semantics' README quotes the same register messages.
- **A compile-time simulation past clang's million constexpr steps: `add_example(... CONSTEXPR_STEPS <n>)`**
  (2026-11-07, 87), never a flag of its own (gcc gets its share through the SDK's `kvasir_constexpr_budget`).
- **A must-fail ctest that builds a target of the tree takes `RESOURCE_LOCK tree_build`** (2026-11-07; 188, 190,
  216 have it): each runs `cmake --build <tree>`, and `ctest -j3` over 216's three ran three ninjas in one tree.
  The next build of build and build_pico printed "ninja: warning: premature end of file; recovering" (fw.py:
  NOT CLEAN), cured by `ninja -C <tree> -t recompact` (kvasir-verify shared-trees.md).

## Shared shapes: flash cells, OLED, net

- `15_flash_eeprom`: CellStore over the flash's last two sectors (`Board::FlashBytes - 2 * SectorSize`, 0x107FE000 on
  F's 8 MiB, 0x101FE000 on a P; `107_flash_cells` uses the same region and continues its count) + a raw
  `eraseAndWrite` record in the 11th sector from the end. Since 2026-10-19 no SimpleEeprom record or import of it.
- Flash sectors from the end: 2-1 15 and 107; 4-3 i2c_testing's boot record; 6 204's scratch page; 7 206's; 8 211's;
  8-7 177's mirror (over 206's and 211's); 9 221's; 10 200's; 11 15's raw record (2026-12-22, was the 5th).
  **The radio's networks are counted from the start: sectors 507 and 508 (0x1FB000)** of every radio board,
  `Kvasir::CYW43::StoredNetworks` - on a Pico W (2 MiB) the 5th and 4th from the end, which 15's record erased until
  then. `common/WifiNetwork.hpp` reads the cell, the target `flash_wifi_settings` writes it; wiznet_playground's is the
  same one, one write serves both. 72 and a chip erase take it. A new example's sector on a 2 MiB flash: a
  `static_assert` against `StoredNetworks` as in 15.
- OLED examples (17, 18, 20, 30): drawing in the `gfx` repo (`gfx::gfx`), panel = kvasir_devices' SSD1306 description
  (`chips/Ssd1306.hpp`, `MonoPanel.hpp`); changes go there accordingly. Text: gfx's checked-in `gfx/fonts/Sans14.hpp`,
  no generator.
- Net examples share `common/Net.hpp` (kvasir_devices' stack, `Kvasir::Net::`, over `kvasir/Net/drivers/W5500_raw.hpp`,
  part of kvasir::devices since 2026-11-23); Startup lists `NetPinConfig, Dma, Spi, Eth` + extras; `Node` is `[[KVASIR_NO_DESTROY]] static` in main().
- Pico 2 W: `Pin::led` is GPIO22 (external); net examples use the radio's LED via LinkLed. `HW::Trng` is in every net
  example's Startup list (Entropy.hpp).

## Examples that judge themselves

- **82..88 judge themselves** (2026-10-01): one `NAME|DONE|...|ok=N|fail=M` line at the end (HOOKS, SHIRQ, CRIT, REGS,
  CANARY, CONTROL, RATE), `NAME|FAIL|<what>` per failed check; `kvasir_bench.py wait-for <tree> <target> 'NAME\|DONE'`
  is the whole test (README "Run it"). Not run on a board when written.
- **194_device_tests / 195_self_test_on_request: Kvasir::Test** (2026-11-01/02, plans/embedded_cpp_ideas/15; skill
  kvasir-bench/device-tests.md). 194: test image (8 tests, a panic, a fault and a watchdog test across 4 boots); 195: an
  application with `OnRequest`. Judge with `Kvasir_SDK/tools/kvasir_test.py run <tree> 194_device_tests_sanitize`
  (195: `--no-flash` after a flash). F 7 pass 1 skip, P 6 pass 2 skip (Dwt.Counts disabled), ub 0, 5/5 runs sanitize +
  release_log and `--repeat 10` on both. **82-94 and 194 are ctests** with `-DKVASIR_DEVICE_TESTS=ON`
  (`add_example(... DEVICE_DONE <TAG>)` / `DEVICE_TEST`): `ctest --test-dir build -L device`, 14/14 on both boards
  2026-11-02 (~5 min a board; the `.build` fixture builds each sanitize image first).
- **gcc's `-fsanitize=undefined` has no float-cast-overflow** (2026-12-24, 244_sanitizer_report): an example that wants a
  sanitizer report from both compilers takes a shift, an overflow or a negation (Kvasir_SDK/cmake/arm_gcc.cmake
  `sanitize_option` against arm_clang.cmake's list).
