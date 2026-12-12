// 44_frequency_counter: what every clock in the chip really runs at. Every two seconds the
// clock block's frequency counter measures the two PLLs, the oscillators, the GPIN inputs
// and the derived clocks against the crystal, and checks clk_sys against a pass window.
// pico-examples' clocks/hello_48MHz prints these numbers after switching clocks; here the
// counter itself is the point.
//
// What it shows
//   - Kvasir::Clocks::FrequencyCounter<ClkRefHz> (chip/rp_common/ClockOutput.hpp): measure()
//     for one Source, kHz with a 1/32 kHz fraction, and check() against a min/max window
//     the hardware evaluates (PASS / FAIL / SLOW / FAST)
//   - the cost of a count: the driver's countTime(interval), CountStep * 2^interval
//     (251 us at the default 8, 4 ms at 12), and the resolution that buys (the log shows 8
//     and 12 side by side for clk_sys); the two intervals are named constants and the log
//     prints the time each one costs as a duration
//   - what it cannot see: the reference is clk_ref, the crystal; a wrong crystal shows as
//     every ratio being right. What it can: the PLL settings, the ring oscillator (about
//     11 MHz, what the boot runs on), the LPOSC (about 32 kHz, the AON timer's tick in the
//     low-power states), an external clock on GPIN0/1 (0 here: nothing connected)
//   - the RP2040 has no LPOSC and no HSTX clock: those two Source names exist only when
//     the RP2040 header does not, so the table's two rows are guarded by __has_include
#include "AssertMessage.hpp"
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/ClockOutput.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using Fc    = Kvasir::Clocks::FrequencyCounter<HW::crystalSpeed>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
struct Named {
    std::string_view       name;
    Kvasir::Clocks::Source source;
};

// The LPOSC and the HSTX clock are RP2350 sources; the chip package names them on every
// chip but the RP2040, whose header is the one thing that says which chip this is.
constexpr std::array sources{
  Named{ "pll_sys",  Kvasir::Clocks::Source::pllSys},
  Named{ "pll_usb",  Kvasir::Clocks::Source::pllUsb},
  Named{    "rosc",    Kvasir::Clocks::Source::rosc},
  Named{    "xosc",    Kvasir::Clocks::Source::xosc},
#ifndef KVASIR_CHIP_RP2040
  Named{   "lposc",   Kvasir::Clocks::Source::lposc},
#endif
  Named{   "gpin0",   Kvasir::Clocks::Source::gpin0},
  Named{   "gpin1",   Kvasir::Clocks::Source::gpin1},
  Named{ "clk_ref",  Kvasir::Clocks::Source::clkRef},
  Named{ "clk_sys",  Kvasir::Clocks::Source::clkSys},
  Named{"clk_peri", Kvasir::Clocks::Source::clkPeri},
  Named{ "clk_usb",  Kvasir::Clocks::Source::clkUsb},
  Named{ "clk_adc",  Kvasir::Clocks::Source::clkAdc},
#ifndef KVASIR_CHIP_RP2040
  Named{"clk_hstx", Kvasir::Clocks::Source::clkHstx},
#endif
};

// The counter's interval is a power of two: a count takes Fc::CountStep * 2^interval. The
// sweep uses the default, the second clk_sys count a longer one for the resolution it buys.
constexpr std::uint32_t coarseInterval = 8;
constexpr std::uint32_t fineInterval   = 12;

// The datasheet's numbers for the two, so a change to the driver's step shows up here.
static_assert(Fc::countTime(coarseInterval) == 251us,
              HW::msg("interval 8 should cost 251 us, the driver says ",
                      Fc::countTime(coarseInterval).count()));
static_assert(Fc::countTime(fineInterval) == 4014us,
              HW::msg("interval 12 should cost 4014 us, the driver says ",
                      Fc::countTime(fineInterval).count()));

constexpr auto measurePeriod = 2s;

// The two pass windows, in the counter's kHz: clk_sys within a kHz of what the clock
// tree says, and a window it is deliberately outside of, to show a FAIL: two thirds to
// nine tenths of clk_sys, so it fails on the 150 MHz and the 125 MHz builds alike (a fixed
// 100..140 MHz would have passed at 125 MHz - the static_assert below is what found that).
constexpr std::uint32_t clkSysKhz    = static_cast<std::uint32_t>(HW::clockSpeedValue) / 1000U;
constexpr std::uint32_t toleranceKhz = 1000;
constexpr std::uint32_t wrongMinKhz  = clkSysKhz * 2U / 3U;
constexpr std::uint32_t wrongMaxKhz  = clkSysKhz * 9U / 10U;
static_assert(wrongMinKhz < wrongMaxKhz);
static_assert(clkSysKhz < wrongMinKhz || clkSysKhz > wrongMaxKhz,
              HW::msg("the second window ",
                      wrongMinKhz,
                      "..",
                      wrongMaxKhz,
                      " kHz is meant to fail, but clk_sys is ",
                      clkSysKhz,
                      " kHz"));

constexpr std::string_view passFail(bool pass) { return pass ? "PASS" : "FAIL"; }
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("44_frequency_counter: reference clk_ref = {} kHz, interval 2^{} = {} per count",
             Fc::refKhz,
             coarseInterval,
             Fc::countTime(coarseInterval));

    HW::Every<Clock> tick{measurePeriod};
    while(true) {
        if(tick.due()) {
            apply(set(HW::Pin::led{}));
            for(auto const& s : sources) {
                auto const f = Fc::measure(s.source, coarseInterval);
                UC_LOG_I("{:>8}: {:>7}.{:02} kHz{}{}",
                         s.name,
                         f.khz,
                         f.hundredths(),
                         f.died() ? std::string_view{"  (stopped during the count)"}
                                  : std::string_view{""},
                         f.timedOut ? std::string_view{"  (the counter never finished)"}
                                    : std::string_view{""});
            }
            {
                auto const t0   = Clock::now();
                auto const fine = Fc::measure(Kvasir::Clocks::Source::clkSys, fineInterval);
                auto const took = Clock::now() - t0;
                UC_LOG_I("clk_sys at interval 2^{} ({} per count): {}.{:02} kHz, {} Hz, in {}",
                         fineInterval,
                         Fc::countTime(fineInterval),
                         fine.khz,
                         fine.hundredths(),
                         fine.hz(),
                         std::chrono::duration_cast<std::chrono::microseconds>(took));
            }
            UC_LOG_I("clk_sys within {}..{} kHz: {}; within {}..{} kHz: {}",
                     clkSysKhz - toleranceKhz,
                     clkSysKhz + toleranceKhz,
                     passFail(Fc::check(Kvasir::Clocks::Source::clkSys,
                                        clkSysKhz - toleranceKhz,
                                        clkSysKhz + toleranceKhz)),
                     wrongMinKhz,
                     wrongMaxKhz,
                     passFail(Fc::check(Kvasir::Clocks::Source::clkSys, wrongMinKhz, wrongMaxKhz)));
            apply(clear(HW::Pin::led{}));
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
