#pragma once
// The examples' config header (kvasir_config.hpp, named by CONFIG_HEADER in CMakeLists.txt): what the libraries look
// up by uc_log::Tag::User - the log backend and the log clock, both complete - and the board's chip and constants.
// uc_log/uc_log.hpp includes it before anything else (UC_LOG_CONFIG_HEADER), so every TU that logs sees the same
// specialisations before any log line, whatever it included first. It never includes uc_log/uc_log.hpp, directly or
// through another header: that is a named #error.

#ifndef EXAMPLES_BOARD_HEADER
    #error \
      "EXAMPLES_BOARD_HEADER is not defined: CMakeLists.txt sets it from -DEXAMPLES_BOARD=... (e.g. \"boards/FeatherRp2350.hpp\")"
#endif

// The board first: it brings Kvasir::Chip::part (the chip package defines it from its KVASIR_CHIP_* macros),
// which every chip header below reads, and defines HW::Board
// (its CrystalHz for the clocks below).
#include EXAMPLES_BOARD_HEADER

// then the log backend and the log clock
#include "AssertMessage.hpp"

#include <chip/rp_common/Clocks.hpp>
#include <chip/rp_common/PinConfig.hpp>
#include <cstdint>
#include <type_traits>

// uc_log's RTT backend asks whether a debugger is attached before it blocks on a full buffer.
// The examples always assume one (uc_log::AlwaysAttached): with BufferMode::skip a full
// buffer drops lines instead of stalling the firmware, so an unattached board keeps running
// either way. A dropped line is not silent: uc_log::LossPolicy::Counted counts it and the next
// line on that buffer says "⚠ N log records lost", and a panic's lines wait for room while the
// printer reads (123_log_loss).
#include <chip/rp_common/WaitBounds.hpp>   // Register::CpuHzCeiling<Tag::User>: the loss policy's CPU ceiling
#include <uc_log/AlwaysAttached.hpp>

#ifdef EXAMPLES_LOG_BACKEND_HEADER
    // An example that brings its own log backend (128_log_stress's variants: each backend and ISR policy under the
    // same stress stream) names the header that specialises uc_log::ComBackend<uc_log::Tag::User>.
    #include EXAMPLES_LOG_BACKEND_HEADER
#elif defined(KVASIR_MULTICORE) && KVASIR_MULTICORE
    // A build with a second core (14_multicore) logs from both. Every (core, context) gets its
    // own RTT up buffer, and a record from an ISR is written with interrupts masked (nested ISRs
    // share their buffer), so no lock is needed anywhere on the log path; the printer shows the
    // buffer index per line, and 2 and 3 are core 1 (thread, ISR). The SIO wrapper that answers
    // "which core am I" needs the chip variant the board header set.
    #include <chip/rp_common/Sio.hpp>
    #include <uc_log/RttLog.hpp>

namespace uc_log {
static constexpr auto rttThreadBufferSize = 16384;
static constexpr auto rttIsrBufferSize    = 4096;

template<>
struct ComBackend<uc_log::Tag::User>
  : public uc_log::RttLog<
      uc_log::AlwaysAttached,
      uc_log::RingLayout<uc_log::TwoCores<Kvasir::Sio::CpuId>>,
      uc_log::Rings<rttThreadBufferSize, rttIsrBufferSize>,
      uc_log::IsrPolicy::MaskedRecord,
      uc_log::LossPolicy::Counted<Kvasir::Register::CpuHzCeiling<Kvasir::Tag::User>::value>> {};
}   // namespace uc_log
#else
    // One RTT up buffer for thread context and one for ISRs. 16 KB each: a burst of log lines
    // right after boot (before the printer has attached) fits. A record from an ISR is written
    // with interrupts masked (uc_log::IsrPolicy::MaskedRecord), so ISRs at different priority
    // levels can share the ISR buffer; Startup refuses that mix of levels otherwise.
    #include <uc_log/RttLog.hpp>

namespace uc_log {
static constexpr auto rttBufferSize = 16384;

template<>
struct ComBackend<uc_log::Tag::User>
  : public uc_log::RttLog<
      uc_log::AlwaysAttached,
      uc_log::Rings<rttBufferSize>,
      uc_log::IsrPolicy::MaskedRecord,
      uc_log::LossPolicy::Counted<Kvasir::Register::CpuHzCeiling<Kvasir::Tag::User>::value>> {};
}   // namespace uc_log
#endif

#include <chip/rp_common/Timer.hpp>
#include <kvasir/Log/SystickLogClock.hpp>
#include <uc_log/LogClock.hpp>

namespace HW {
// 150 MHz is the RP2350's rated system clock, 125 MHz the RP2040's usual one (rated 133);
// the PLL settings are computed from these two numbers at compile time
// (chip/rp_common/clock_config.hpp). The crystal is the board's (every board here carries
// a 12 MHz one).
static constexpr auto clockSpeedValue
  = Kvasir::PinConfig::isRp2040(Kvasir::Chip::part) ? 125'000'000 : 150'000'000;
static constexpr auto crystalSpeed = Board::crystalHz;

// The clock tree as Startup resources: what coreClockInit programs (clk_sys and clk_peri
// at ClockSpeed, clk_ref from the crystal, clk_adc and clk_usb at 48 MHz), so every driver's
// `clockSpeed` is checked at compile time against the clock its block really counts
// (chip/rp_common/Clocks.hpp): a UART config saying 200 MHz on this 150 MHz build is a
// build error, not a wrong baud rate. ClockSettings below carries the same list.
using ClockProvides = Kvasir::Clocks::DefaultProvides<clockSpeedValue, crystalSpeed>;

/// The rate the clock tree programs a clock to, read off `ClockProvides`
/// (Kvasir::Hal::hzOf): `hzOf<Kvasir::Clocks::ClkRef>()` is the crystal. A clock the tree
/// does not program is a build error, which is what keeps a driver's "counts clk_ref" from
/// silently becoming a number.
template<typename Which>
consteval unsigned long long hzOf() {
    static_assert(Kvasir::Hal::providersOf<Which>(ClockProvides{}) == 1,
                  msg("the clock tree provides this clock ",
                      Kvasir::Hal::providersOf<Which>(ClockProvides{}),
                      " times, expected exactly once"));
    return Kvasir::Hal::hzOf<Which>(ClockProvides{});
}

// The default clock of the single-core examples: the Cortex-M33 SysTick, counting the core
// clock (6.7 ns per tick) into a 64-bit std::chrono time_point. It is a per-core peripheral:
// its overrun counter is advanced by one core's SysTick interrupt, so it must only be read on
// the core that owns it. `minOverrunTime` is how long its overrun counter must count without
// wrapping: years(15) is ~4.2e9 wraps of the 24-bit counter at 150 MHz, which still fits a
// 32-bit counter (it wraps after ~15.2 years at 150 MHz, ~18.3 at 125 MHz); past ~152 MHz, or
// for a longer time, the counter is 64-bit (core_cortex_common SystickReading.hpp OverrunWord). The SDK's default
// (kvasir/Log/SystickLogClock.hpp): processor clock, ClockSpeed, years(15).
using SystickClock = Kvasir::Log::SystickLogClock<clockSpeedValue>;

// The alternative: the chip's TIMER0 block (the RP2040's one TIMER), 64-bit, one microsecond,
// one counter for the whole chip. It reads the same on both cores and needs no interrupt,
// which is why the multicore example (and any application where core 1 needs the time) uses
// it. 10_timer_clock shows both side by side.
struct TimerClockConfig {
    static constexpr unsigned instance = 0;
    // The tick generator counts clk_ref, i.e. whatever the clock tree feeds it (the crystal).
    static constexpr auto tickClockHz = hzOf<Kvasir::Clocks::ClkRef>();
};

using TimerClock = Kvasir::Timer::TimerClockBase<TimerClockConfig>;

#if defined(KVASIR_MULTICORE) && KVASIR_MULTICORE
using LogClock = TimerClock;
#else
using LogClock = SystickClock;
#endif
}   // namespace HW

// The clock uc_log stamps every line with. Whichever clock is named here has to be in the
// Startup list, otherwise the timestamps stand still.
namespace uc_log {
template<>
struct LogClock<uc_log::Tag::User> : public HW::LogClock {};
}   // namespace uc_log
