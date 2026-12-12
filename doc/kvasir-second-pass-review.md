# Second-pass review of the examples (2026-09-14)

The first review (`kvasir-idiom-review.md`) made the examples constexpr-first. This pass read
every example, every shared header and the tooling again with a different lens: correctness
against what the drivers actually do, ISR/loop ordering, ignored results, duplication, the
C++26 the toolchain really enables under the project's flags, and whether tooling and docs
still match the tree. Everything below was implemented the same day; the "done" notes say how.

## 1. Bugs found and fixed

| ex | what was wrong | done |
|---|---|---|
| 56 | `NorFlash::done()` consumed the completion inside `!busy() && !done()`: the state machine never left `Phase::id`, the README's log was unreachable | `takeDone()` read once per pass; driver gained non-consuming `finished()` |
| 70 | the partition id read was past the bounds guard (OOB on a stack array); the bootrom's word count `rc` was never the bound, so zeroed stack decoded as partitions; `perms()` returned a view into a static | walk bounded by `rc`, id re-checked; `perms()` returns a `StaticString` |
| 25, 29, 31 | `static_cast<uint32_t>(celsius * 10)`: UB below 0 C | `HW::Adc::toDeciCelsius()` (signed, asserted on a negative vector) |
| 29 | on the radio boards the LED pin was never configured (`Link<true>::PinConfig` had no `led`, the W5500 branch owned it): `/led/*` did nothing | Net.hpp owns link pins only; every example that drives the LED lists `HW::LedPinConfig` |
| 15 | on the RP2040 the store is a linker `.eeprom` section, not `StorageAddress`; log and README named an address nothing touched | `SimpleEeprom::address()` logged; `writeValue()` reports written/unchanged |
| 72 | one global interrupt guard across a multi-second chip erase lost every SysTick overrun; "erased" was asserted, not observed | one guard per bootrom call; eyecatcher read back through XIP |
| 24 | the reduction ran in the DMA ISR at priority 0 (the driver's default) with 64-bit folds and a double sqrt; FIFO overrun never checked | `isrPriority` stated; 32-bit arithmetic, float sqrt; `Adc::fifoOverran()` + `restart()` |
| 23 | 64-bit one-shot deadline plain-stored by main, read by the alarm ISR | crosses as the comparator's 32-bit word in an atomic |
| 12 | `Dma::start(span, span)` silently did nothing on a size mismatch; the wait spun forever | driver returns `[[nodiscard]] bool`; wait bounded, aborts on timeout |
| 14 | `Core1Tasks::post()` futures never checked; `OverflowPolicyAssert` killed the firmware after four abandoned slots | `valid()` checked, `OverflowPolicyIgnore`, one toggle per ring |
| 07 | the 129th byte of a long line was dropped | one-byte carry |
| 43 | loop `measure()` and the resus ISR's `measureRaw()` shared FC0 unguarded, with unbounded polls | driver polls bounded (`Frequency::timedOut`); `measureGuarded()` from the loop |
| 04 | `HoldOff` meant "50 ms of silence", not "since the last press" | `lastPress` updated only on an accepted press; both edge counters in one atomic |
| 36, 39, 65, 69 | unbounded spins | deadlines from the known rates, warnings on expiry |
| 69, 75 | a `UC_LOG_C` guard that then continued (dead in `release`) | the dependent half is skipped |
| 39 | signed wrap in `now - last` (UB under `sanitize`) | unsigned subtraction |
| 32 | `countRate` derived from the `double` divider while the hardware runs on `Div16` | driver derives from `Div16`; `DivExact` asserted |
| 52, 30, 13, 17, 21, 27, 28, 76 | underflow in `centred()`, two different SNTP offsets, frame timers that burst after a stall, counters counting the wrong thing | fixed as listed in the example headers |

## 2. What the packages gained

- **uc_log**: the no-log `UC_LOG` odr-uses its arguments without evaluating them (a constant-false
  conditional inside a block that has `sc::literals` in scope), so a variable that exists only
  as a log argument no longer needs `[[maybe_unused]]` (140 attributes deleted). `uc_log::AlwaysAttached`.
- **core** (both M33 and M0+ `Systick.hpp`) and `Timer.hpp`: `delay(duration)`, `delayUntil(time_point)`.
- **rp_common**: `Dma::start(span, span) -> bool`; `Adc::tryReadOnce<Channel>()`,
  `ADCDmaBehavior::fifoOverran()`; `Counter::DivExact`, `countRate` from `Div16`;
  `FrequencyCounter::countTime()`, `CountStep`, `measureGuarded()`, `Frequency::timedOut`;
  `Resus::MaxTimeout`; `Uart::TxDmaTarget`/`RxDmaSource`; `Kvasir::Bootrom::{flashErase,
  flashWrite, getPartitionTableInfo, flashRuntimeToStorageAddr, otpAccess, PtInfoFlags, PtInfo,
  OtpCmd, Otp::Rows}`; `serialNumberView()`; `SimpleEeprom::address()`, `writeValue() -> bool`;
  `Kvasir::Clocks::hzOf<Which>(list)`.
- **Kvasir_SDK**: `StaticString::put(string_view)`, `putUint()`.
- **kvasir_devices**: `Kvasir::Units` (`Devices/Quantities.hpp`; `Kvasir::I2C::Units` stays as
  an alias) with `Units::in(quantity, unit)`; `NorFlash::finished()/takeDone()`;
  `Ht16k33::BlinkRateCount`; `Max7219::DigitCount`, `MaxIntensity`.

## 3. common/ after the pass

- Three pin maps (`boards/pinmaps/{PicoBreakout,PicoRadio,Feather}.hpp`) instead of six copies;
  the nine board checks live once in Board.hpp, driven by `HW::Board` and `Pin::RequiredPins`,
  plus the NeoPixel PIO-window check. The board contract also checks the link-pin sets
  (`EthLinkPins`/`WifiLinkPins`), bus instance ranges and `FlashBytes % SectorSize`.
- `HW::logBoardBanner()` is every example's first line. `HW::LedPinConfig`, `HW::Every<Clock>`
  (Periodic.hpp), `HW::I2cBus`, `HW::SpiStack`, `HW::AdcConfig`/`AdcStreamConfig` (Buses.hpp),
  Oled.hpp, `HW::startNode()` + `HW::LinkWatcher` (Net.hpp), `HW::msg()` (AssertMessage.hpp),
  AdcChannels.hpp. Units.hpp is host-compilable and tested (`cmake -S tests -B build_host`).
- Every DMA config states `isrPriority` (the driver default 0 is the highest priority).

## 4. C++26, probed with the exact compile line

Used: P2741 user-generated `static_assert` messages (`HW::msg`), pack indexing (40),
`= delete("reason")` (Units.hpp), `if consteval` (`altitude()`), `static operator()`
(`uc_log::AlwaysAttached`), `[[assume]]` (`Adc::fraction/toVolts`).

Rejected, with the reason, so nobody re-checks: `#embed` is a hard error under
`-pedantic-errors` (`-Wc23-extensions`) and there is no candidate blob;
`views::enumerate/chunk/stride/cartesian_product`, `std::start_lifetime_as`,
`std::is_within_lifetime`, `<inplace_vector>`, constexpr `<cmath>` and constexpr
`std::to_string` are absent from the vendored libc++; `std::ranges::contains`,
`string_view::contains`, `views::zip`, `span{init-list}`, `ranges::to`, deducing this are
available but had no site where they would improve an example.

## 5. Tooling and docs

`devcycle.sh` builds the printer it starts and derives the J-Link device from the tree;
CI runs the six-board warning-free build; `just sizes / test / format / format-check /
warnings-audit`; `pioasm` programs are generated on first use; glaze's `-Wno-missing-braces`
no longer leaks into the examples; the docs' counts, exclusions and layout blocks match the
tree; `doc/sdk-coverage.md` lists what no example shows.

## 6. Left for later

- `HW::Every` has one fixed period; 20 and 74 keep explicit deadlines (variable rate, two
  distances). A `restart(period)` would let them adopt it.
- The SDK's `-Wno-` list: eleven suppressions produced zero diagnostics on this corpus; the
  `warnings-audit` recipe is there to prove it per suppression before removing any.
- `.clang-format` is the machine default and would rewrite 46 of 76 files; formatting was not
  applied.
- Sibling projects still define their own `DebuggerPresent`, `ClockSettings` and pin aliases;
  test_examples' `HWConfigCommon.hpp`/`Board.hpp` are the reference to copy from.
