# Kvasir-idiom review of the examples (2026-09-14)

> **Implemented the same day.** Everything below was done, including section 3's package
> additions (the names are in test_examples/CLAUDE.md under "Conventions"), with these
> deviations: `LaunchTimeout` keeps its millisecond count (a `std::chrono::duration` is not
> a structural type, so it cannot be a template argument); `HW::EthSpiConfig` /
> `WifiSpiConfig` became `HW::NetLink::SpiConfig` (a namespace-scope name cannot be made
> dependent on the board); the `quantity_point` idea for temperatures was left as the design
> choice it is; 10's SysTick period is an exact `duration<int64_t, ratio<1, clockSpeedValue>>`
> logged next to a float-nanosecond view; 08's optional result travels as an encoded
> `std::atomic<std::uint32_t>` (a two-byte atomic is not lock-free on the M0+). Two things
> the new asserts caught at once: 44's "window that must fail" contained the RP2040's 125
> MHz, and 08's `is_always_lock_free` on the RP2040. Verified: all four variants of every
> example on all six board trees build warning-free; 06 and 67 ran on the Feather.

Every `examples/*/main.cpp` and every header under `common/` was read for what could
be more Kvasir-like: more `constexpr`/`consteval`, more compile-time checks, less
preprocessor, more of the C++26 the toolchain already has. This is a review, nothing
was changed. Rank: **[high]** fixes a wrong result or a silent overrun / makes a
build-time check out of a runtime assumption; **[med]** removes hand arithmetic,
magic numbers or duplicated facts; **[low]** reads better.

Toolchain facts the proposals rely on (clang 22.1.8, the SDK's vendored libc++):
`std::expected`, `std::to_underlying`, `std::byteswap`, `std::bit_cast`,
`std::ranges::fold_left`, `std::ranges::minmax`, `std::chrono::year_month_day` /
`hh_mm_ss`, saturating arithmetic, floating-point NTTPs are all available.
**Not** available: `<inplace_vector>` (no header) and constexpr `<cmath>` (the
`version` table lists both, the defines are off). Nothing below uses reflection or
contracts.

## 1. The one real bug

**ADC temperature channel is a literal `4`** in 06, 18 (`ChannelTemp = 4`), 25, 29,
31 (`Adc::readOnce(4)`). `chip/rp_common/ADC.hpp` `Detail::tempSensorChannel()`
returns 8 on the RP2350B, and the rp2350b tree builds all five, so there they read
GPIO44 and log it as the die temperature. `ChannelA0 = 0` is right on every board
only because the B variant's A0 is GPIO40 = channel 0.

Fix in the examples: `Kvasir::ADC::Detail::tempSensorChannel()` and
`Detail::pinToAdcChannel<N>()`; better a `HW::Adc::TempChannel` /
`channelOf(Pin::a0{})` in `common/Units.hpp` so the five share it. Cleanest: the
chip package promotes the two helpers out of `Detail` and offers a
`readOnce<Channel>()` that `static_assert`s the channel against the config's mask.

## 2. Themes, ranked by what they buy

### 2.1 The preprocessor stands in for constexpr facts  [high]

`EXAMPLES_CHIP_RP2040`, `EXAMPLES_CHIP_RP2350B`, `EXAMPLES_BOARD_WIFI`,
`EXAMPLES_FLASH_BYTES` and six `EXAMPLES_BOARD_*` defines drive `#if` chains in
HWConfigCommon.hpp (x2), Net.hpp (x7), Entropy.hpp (x2), Board.hpp (x6), and in
15, 26, 44, 67, 68, 72. All of them are derivable from two things the type system
already holds: `Kvasir::Chip::part` and a `HW::Board` struct.

The one move that unlocks the rest: the **board header** sets `Chip::part`
(before it includes HWConfigCommon.hpp) and carries `Wifi`, `FlashBytes`,
`crystalHz`. Then

- `clockSpeedValue = isRp2040(Chip::part) ? 125'000'000 : 150'000'000` (the trait is
  in `rp_common/PinConfig.hpp:13`),
- Net.hpp keys on `HW::Board::Wifi` (defined in all six board headers, used
  nowhere today): `Spi`/`Eth` via `std::conditional_t`, `bringUpLink` via
  `if constexpr (requires { eth.connect(...); })`, the way `LinkLed::service`
  already does it; 26 loses its `#if` too,
- 15 and 72 read `HW::Board::FlashBytes` (the Feather has 8 MiB, today it inherits
  the RP2350 blanket 4 MiB),
- Entropy.hpp, 44, 67, 68 branch on `__has_include("chip/rp2040.hpp")`, the chip
  package's own idiom (18 uses in rp_common), or on `isRp2040(Chip::part)`.

What must stay `#if`: the `#include` of a chip-specific header (`Trng.hpp`,
`Rtc.hpp`, `Powman.hpp` `#error` on the wrong chip). CMake keeps `EXAMPLES_BOARD`
to pick `CHIP_ROOT` and one header path (`#include EXAMPLES_BOARD_HEADER` instead
of the six-way chain; at least add `#else #error` instead of silently defaulting to
the Feather).

### 2.2 The board interface is implicit  [high]

Six board headers agree on ~26 pin names and four `Board` constants by convention.
A seventh board that lacks `Pin::button` fails inside example 20's driver config.
Board.hpp should state the contract once: a `BoardDescription` concept for the
`Board` struct (instances, `Wifi`, `FlashBytes`, `EthSpiInstance` required unless
`Wifi`), and a `brigand::list<Pin::led, Pin::sda, ...>` naming every pin an example
may use, so a missing name errors on that line. The six copies of
`detail::Gpio<N>` become one `HW::Gpio<N>` next to it, plus a
`pinOf(PinLocation<P, N>)` helper (see 2.6).

Board facts stated in prose that the chip package can assert: "D13 is GPOUT0"
(`gpoutOf`), "slice 4 B, only a B pin can be a counter input"
(`getPwmChannelInfo`), "all three in one group of eight" (`/ 8`), "STEMMA QT is
I2C1" (`isValidI2cPin`). Each is one `static_assert` in the board header.

### 2.3 Invariants stated in comments, not code  [high/med]

One `static_assert` each:

| example | comment today | assert |
|---|---|---|
| 32 | "15000, which fits the 16-bit counter" | `MaxCount <= numeric_limits<uint16_t>::max()`; `max(TestDuties) <= top + 1`; `top + 1 == 1000` for the per-mille log |
| 11 | feed 250 ms vs `overrunTime = 1s` | `FeedPeriod < WatchdogConfig::overrunTime` |
| 36, 37 | `received`/`lineBuffer` 64 filled up to `Text.size()` | `Text.size() <= buffer.size()` or size the buffer from `Text` (an overrun today, not a build error) |
| 07 | `txBuffer` 160 = 6 + 128 + 2 + slack | size it `Prefix.size() + LineCapacity + Eol.size()` |
| 33, 35 | "64 bytes at 115200 take 5.6 ms" | compute `WireTime` from `baudRate`, assert it is under the wait |
| 41 | modulo of a 32-bit draw is unbiased | `std::has_single_bit(Bins)` |
| 20 | "two 14 px rows on 32 rows" | `2 * RowH <= OledConfig::Height` |
| 15 | "must be trivially copyable" | `is_trivially_copyable_v<Settings>`, `sizeof(Settings) + sizeof(crc) <= SectorSize` |
| 75 | DHCP pool inside the AP subnet | `(poolBase & subnet) == (ip & subnet)` via `net::to_uint32`; `poolSize <= Traits::DhcpLeases` (the server clamps silently) |
| 05 | "the divider comes out as 585 in 8.4" | `LedPwm::InitialDiv16 == ...` from the config |
| 42 | "clk_sys / 10" in the format string | `outputHz(clockSpeedValue) == clockSpeedValue / Div` |
| 69 | "as big as the cache", `%` in `work()` | `sizeof(Table) == 16 KiB`, `has_single_bit(Table.size())` |
| 34 | check values `0xcbf43926`, `0x29b1`, the residue, all as text | `Software::crc32/crc16Ccitt` are constexpr: assert them over a `constexpr` "123456789" |
| Units.hpp | ADC conversions shared by four examples, untested | `toVolts(4096) == Reference`, `toCelsius(876)` near 27 C, the slope negative |
| Net.hpp | `de:ad:be:ef:00:42` | unicast + locally administered bit on octet 0 |
| 50, 65, 67 | `__DATE__` parser, hex digest parser | make them `consteval`, hoist to a namespace-scope `constexpr`, assert ranges; a mis-parse becomes a build error instead of a wrong clock / "WRONG" |

### 2.4 Compile-time-known values computed at runtime  [med]

- 05 `gamma(level, Steps, getTop())`: a register read feeding a runtime divide,
  while `LedPwm::InitialTop` is constexpr. A lambda-built `std::array` ramp.
- 13, 76 `wheelColor()` per frame: `constexpr`, a 360-entry `Wheel` table (1080 B of
  flash), `hue = (hue + 1) % Wheel.size()`. The two files carry an identical
  `Grb`/`wheel`; 22 and 76 an identical `halfPeriodCycles` (76 calls it with the
  literal `2`).
- 14 `table[i] = i * 7` filled in `main()` (core 1 could see it half filled):
  constexpr table, constexpr `checksum()`, `constexpr auto Expected`.
- 22 `halfPeriodCycles(Rates[which])` twice per turn: a `HalfPeriods` table plus
  `all_of(Rates, ...)` guarding the `- 4U` underflow.
- 40 `hz(div)` evaluated inside the log; the tenths-encoded `DivTimes10` NTTP is a
  workaround for a restriction C++20 removed: `template<..., double Div>`.
- 52 `centred()` pads five literals every two seconds: constexpr, a
  `constexpr std::array<Text, 5>`, assert each fits the row (silently cut today).
- 35 `Word0..Word5`, a hand-summed `TotalBytes`, `blocks<7>`: a
  `constexpr std::array<string_view, 6>`, a constexpr sum, `ranges::transform`.
- 42 `outputHz()` is constexpr and called at runtime.

### 2.5 The standard library reimplemented  [high for 30/67]

- 30 `civilFromUnixTime` (Hinnant's days-to-civil, 30 lines) and 67 `DateTime`,
  `fromUnixTime`, `daysFromCivil`: libc++ ships them constexpr and tzdb-free:
  `floor<days>`, `year_month_day{sys_days}`, `hh_mm_ss{tp - d}`, and
  `sys_days{y/m/d} + hours + ...` for the build epoch. Year, month and day become
  distinct types. 67's `wallNow()` should return a `sys_time<milliseconds>`, not a
  duration, and `BuildEpoch` a `sys_seconds`; `hours{24*365*40}` is `years{40}`.
- 27, 31 hand-assembled text lines with duplicated `put`/`putNumber` lambdas:
  `net::TextWriter<N>` (put, putUint, view) is exactly this and clamps.
- 25 retypes the RP2 temperature formula that `Units.hpp` has as `Adc::toCelsius`
  (29 uses it); 18 uses `4095.0f` where Units.hpp says 4096; 48 respells
  `MetrePerSecondSquared`'s unit; 21 the DS18B20's 1/16 LSB as a bare float.
- 72, 43 `while(Clock::now() < until) {}`: `Clock::delay<milliseconds, N>()`.
- Entropy.hpp's RP2040 branch hand-rolls the bit loop `net::EntropyPool::stir_bits`
  provides, and `harvestEntropy()` is written twice; a `next64()` on the ROSC
  placeholder gives one body.
- 16, 24, 41, 14, 34: hand loops for sum/min/max with `0xFFFF` sentinels:
  `ranges::fold_left`, `ranges::minmax` with a structured binding.

### 2.6 Reaching past a driver's public surface  [med]

- `Kvasir::Clocks::Detail::pinNumber(pin)` in 54, 55, 56 (each includes
  ClockOutput.hpp only for it), `Pio::detail::pinNumber` in 39,
  `PWM::detail::getChannel` in 32. `Io::PinLocation<Port, Pin>` has no
  public pin number; every driver reinvents a lambda for it. A two-line local
  `template<int P, int N> constexpr int pinOf(PinLocation<P, N>)` fixes the
  examples; one public accessor in the SDK's `Io/Types.hpp` fixes everyone.
- `Uart::rxbuffer_.popInto(...)` in 07, 33, 35, 36: a trailing-underscore member;
  needs a `receive()`/`rxQueue()` accessor in `UART.hpp`.
- 43 `PLL::Registers<0>` for "the system PLL"; `clock_config.hpp` has the same
  private alias. A `PllSys` alias in the chip package.

### 2.7 Thresholds compared after leaving the type system  [med]

19 `lux < 10.0F` after `numerical_value_in`; 54 `accel[2] < 8000` (0.49 g in the
scale Units.hpp encodes: compare `acceleration(raw) < 0.5F * StandardGravity`);
23 `n % 500` for "half a second" (`500ms / tickPeriod`); 49 `reading % 4`
"once a second" (`1s / Mcp9808::Temperature::Period`, asserted exact); 20
`milliseconds{500 / blinkHz}`; 59 `* 8 / 1000` twice. Convert the constant into
the quantity once, compare there; `numerical_value_in`/`.count()` at the log site.

### 2.8 Durations restated as text or bare numbers  [med/low]

"in 10 s", "every 5 s", "once a second" in 26, 28, 43, 49, 73, 75 while the
period is a literal `10s` at two sites: a named `constexpr` duration logged as
`{}`. Bare-number lengths of time: 52 `std::uint32_t seconds` (use
`std::chrono::seconds` and `hh_mm_ss`), 15 `blinkPeriodMs` in the flash record
(a `duration<uint32_t, milli>` is just as trivially copyable), 18
`Readings::uptimeS`, 10 `SystickPeriod` truncating 6.67 ns to `6ns` on the
150 MHz build (`duration<int64_t, ratio<1, clockSpeedValue>>{1}` is exact).

### 2.9 Chip-package constants re-derived by hand  [high for 70]

- 70 decodes permission bits with `"srSRbB"` and `w >> (26 + i)`, and `pflags & 0x1
  // HAS_ID`, while `chip/picobin.hpp` names `PartitionPermission::S_R ...
  NSBOOT_W` and `PartitionFlags::HAS_ID`. The `& 0x1FFF` / `>> 13` sector fields
  are the inverse of picobin's `permissions_and_location()`.
- `0x1000'0000` and `4096`/`256` in 15, 65, 69, 70, 72: no `XipBase`,
  `SectorSize`, `PageSize` exists in `chip_rp2350` (`flash.hpp` carries the
  literals inline too). One-line additions there.
- 69 streams from `reinterpret_cast<uint32_t const*>(0x1000'0000 + 0x1000)`; the
  constexpr `Table` already lives in flash, is aligned, has a size, and would let
  the DMA copy be compared against a compile-time truth.
- 71 gathers bytes with shifts: `std::bit_cast<std::array<uint32_t, 8>>(raw)`.
- 53 nine magic NMEA field indices: `enum class Gga : size_t { time = 1, lat, ... }`
  with `std::to_underlying`.
- 51 `static_cast<BlinkRate>((uint8_t(blink) + 1) % 4)`: `to_underlying` and an
  enumerator count; `Ht::Brightness::Value` / `Initial` exist for the `15`.
- 20 `int cursor` with `case 0..3`: `enum class Entry : uint8_t`.

### 2.10 ISR-to-loop data outside the atomic convention  [high, one site]

68: `Stamp due{}; // ISR only`, but `main()` logs `due` while the alarm ISR
writes it: a torn 64-bit read. Compute the next deadline from the acquired
count, or publish the 32-bit rep through an atomic as `late` already does. 24
copies `slots[seq % 2]` while the ISR may write the same slot (the comment admits
the window): a seqlock-style re-check of `published` after the copy. Everything
else routes ISR data through `std::atomic` / `Atomic::Queue` correctly.

### 2.11 Small modern-C++ wins  [low]

08 designated-initialised `Request`; 08 one `atomic<optional<Result>>` instead of
flag + value; 18 `optional<float>` instead of `tempFiltered`+`tempPrimed`; 30, 50
`optional` instead of `-1`/`0` sentinels; 13, 76
`std::span{pixels}.subspan(which, 1)`; 37 `std::as_bytes(std::span{Text})`; 65
`std::byteswap(bit_cast<uint32_t>(...))` for the big-endian word; 12
`std::ranges::copy`; 31 `std::min(backoff * 2, MaxBackoff)`; 20 `std::clamp`;
`DebuggerPresent::operator()` as `constexpr ... const noexcept`; `Rect{70,20,56,8}`
designated (18); 40's four-way `switch` over `Sm0..Sm3` as an index-sequence
fold over a tuple.

## 3. What the examples cannot fix alone (chip / SDK / net gaps)

| package | addition | unblocks |
|---|---|---|
| Kvasir_SDK `Io/Types.hpp` | public pin number on `PinLocation` | 32, 39, 54, 55, 56, board asserts |
| chip `ADC.hpp` | `tempSensorChannel`, `pinToAdcChannel` out of `Detail`; `readOnce<Channel>()` | 06, 18, 24, 25, 29, 31 |
| chip `flash.hpp` | `XipBase`, `SectorSize`, `PageSize` | 15, 65, 69, 70, 72 |
| chip `BootInfo.hpp` | PT_INFO result-word masks; a sector-field decoder next to `permissions_and_location()` | 70 |
| chip `UART.hpp` | a public receive accessor | 07, 33, 35, 36 |
| chip `pwm.hpp` | public `Slice` on `PWM<>` | 32 |
| chip `ClockOutput.hpp` | `Output::DivInt`; `Frequency::hundredths()`; `PllSys` alias | 42, 44, 43 |
| chip `clock_config.hpp` | `DefaultClockSettings::Settings<ClockSpeed, crystalSpeed>` alias | the 10-line `ClockSettings` repeated in three projects |
| chip `DMA.hpp` | `start(span, span)` overload | 12 |
| pioasm | emit `CyclesPerBit` for uart_tx/uart_rx as it does for ws2812 | 36, 37 |
| kvasir_devices | `Max31820::DegreesPerLsb`; public `Columns` on `Hd44780Pcf8574` | 21, 52 |
| Kvasir_SDK `SecondaryCore` | a duration-typed launch timeout | 14 |

## 4. Suggested order

1. The ADC channel (five examples, wrong output on one tree). Half a day with the
   `Units.hpp` helper.
2. `common/`: board header owns `Chip::part`/`Wifi`/`FlashBytes`/`crystalHz`,
   the board contract in Board.hpp, Net.hpp on `Board::Wifi`, Units.hpp asserts.
   This deletes four CMake defines and every `#if` outside includes.
3. The `static_assert` table in 2.3 and the two ISR reads in 2.10: one line each.
4. 30 and 67 onto `<chrono>` calendar types; 27/31 onto `TextWriter`; 70 onto
   `Picobin`.
5. The constexpr tables (05, 13/76, 14, 22, 35, 40, 52) and the `detail::` reach
   (local `pinOf` now, SDK accessor later).
6. The rest of 2.7 to 2.11 as each example is next touched.

## 5. Per-example index

Findings by example, highest rank first; "fine" means nothing significant.

01 [low] `7` in the log vs `Pin::led`. 02 fine ([low] `% 3` vs enumerator count).
03 fine ([low] constexpr `sample()` + assert). 04 fine. 05 gamma table, divider
assert, `RampTime / Steps`. 06 **ADC channels**. 07 buffer size, `ranges::copy`,
`rxbuffer_`. 08 [low] designated `Request`, one atomic. 09 fine. 10 `SystickPeriod`
truncation. 11 feed-vs-timeout assert. 12 [low] `bit_cast`, `sizeof`. 13 wheel
table, wrong "kHz" arithmetic in the log (`/187`, "10 cycles" vs the program's 12).
14 constexpr table + checksum. 15 duration in `Settings`, trivially-copyable and
sector-fit asserts, `XipBase`. 16 [low] `fold_left`. 17 [low] ball geometry
constants. 18 **ADC channels**, `4095`, optional, uptime duration. 19 lux
threshold as a quantity. 20 `enum class Entry`, row assert, `clamp`. 21 [low]
`DegreesPerLsb`. 22 `HalfPeriods` table + underflow assert. 23 `500ms / tickPeriod`.
24 `ranges::minmax`/`fold_left`, `uint16_t` fields, slot re-check. 25 **ADC
channel**, retyped temperature formula, `4096` chunk. 26 [low] `StatsPeriod`; loses
its `#if` with Net.hpp. 27 `TextWriter`, constexpr endpoint. 28 [low] `EchoPort`,
`StatsPeriod`. 29 **ADC channel**, [low] timeouts named. 30 **calendar types**,
optional. 31 `_ip` literal for the target, `TextWriter`, `min` backoff. 32
**16-bit counter assert**, duty asserts, `detail::getChannel`. 33 `BurstTime`
from `baudRate`. 34 **CRC asserts**, `string_view` input, `bit_cast` serialisation,
endian assert. 35 word list constexpr, wire-time assert, `Eol`. 36 `received`
size assert, `CyclesPerBit`, `rxbuffer_`, `LineEnd`. 37 one `FramingMask`,
`CyclesPerBit`, `lineBuffer` assert, `as_bytes`. 39 `detail::pinNumber`. 40 double
NTTP, constexpr `Hz` table, tuple fold. 41 `minmax`, power-of-two assert,
`WordsPerFill == 6`. 42 `Div` once, `outputHz` constexpr. 43 [low] `PllSys`,
`Clock::delay`, `Period` logged. 44 [low] interval constants, `hundredths()`. 47
fine. 48 [low] `MetrePerSecondSquared::unit`. 49 `1s / Period`. 50 consteval
`buildTime` + asserts, optional. 51 `to_underlying`, `Brightness::Value`, constexpr
digit split. 52 constexpr `Messages` + fit asserts, `hh_mm_ss`, `Columns`. 53
NMEA field enums. 54 `detail::pinNumber`, accel threshold as a quantity. 55
`detail::pinNumber`, `Modules` once. 56 `detail::pinNumber`. 59 [low]
`kbitPerSecond`, `Interval`. 65 consteval `fromHex`, `XipBase`, `byteswap`. 67
**calendar types**, `sys_time`, `years{40}`, epoch assert. 68 **torn `due` read**.
69 stream `Table`, `sizeof`, named multiplier, cache-size asserts. 70 **Picobin
constants**, sector-field decoder, PT_INFO masks, `XipBase`. 71 `bit_cast`, row
constants, sized spans. 72 `Clock::delay`, `PageBytes`, `FlashBytes` assert. 73
[low] `HalfPeriod`. 74 fine. 75 DHCP pool asserts, `EchoPort`. 76 `BlinkHz`
constexpr + assert, wheel table (shared with 13), `subspan`.
