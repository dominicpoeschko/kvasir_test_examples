// 205_clock_checks_off: Kvasir::Clocks::XoscStartupConfig's two switches for what the RP clock init records and
// verifies, both off. 204_clock_tree_checks shows them on (the default): a Clocks::CrystalCheck record of every
// crystal check, and clk_sys counted against the crystal before the full clock's flash timing goes on and before a
// flash write. Off, neither is built: the crystal check still runs (XoscMeasured's counts), the ROSC's randomisation
// still goes off first (roscRandomisationOff, a switch of its own), but the record accessors say none and the flash
// timing and the queries go by the registers. What an image that runs from flash may choose - a flash timing that is
// wrong for the clock stops such an image at once, so only a RAM image needs the counts - to save the code: about
// 1 KB of a small image.
//
// Judges itself: CLKOFF|DONE|ok=..|fail=..
#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/ClockOutput.hpp>
#include <chip/rp_common/DegradedBoot.hpp>
#include <chip/rp_common/XipTiming.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

// the default measured start, without the record and without the counts of clk_sys
struct Lean : Kvasir::Clocks::XoscMeasured {
    static constexpr bool recordCheck  = false;
    static constexpr bool verifyClkSys = false;
};

template<>
struct Kvasir::Clocks::XoscStartupConfig<Kvasir::Tag::User> {
    using type = Lean;
};

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using Fc       = Kvasir::Clocks::FrequencyCounter<HW::crystalSpeed>;
using Degraded = Kvasir::Clocks::DegradedBoot<HW::ClockSettings>;

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("CLKOFF|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

bool within1Percent(std::uint32_t khz,
                    std::uint32_t want) {
    return khz > want - want / 100U && khz < want + want / 100U;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    judge(Kvasir::Clocks::initResult() == Kvasir::Clocks::InitResult::ok,
          "the clock init finished: the crystal measured as before");
    judge(!Kvasir::Clocks::lastInitCrystalCheck(),
          "no record of the boot's check (lastInitCrystalCheck)");
    judge(!Degraded::report().bootCrystal && !Degraded::report().lastTryCrystal,
          "none in DegradedBoot::Report either");
    judge(HW::ClockSettings::crystalStarted() && !Kvasir::Clocks::lastTryCrystalCheck(),
          "a run-time try works and records nothing");

    // what the full tree runs at, by the frequency counter (an explicit measurement, not one of the switches')
    auto const sysKhz = Fc::measure(Kvasir::Clocks::Source::clkSys).khz;
    UC_LOG_I("CLKOFF|FREQ|clk_sys {} kHz", sysKhz);
    judge(within1Percent(sysKhz, static_cast<std::uint32_t>(HW::clockSpeedValue / 1'000)),
          "clk_sys at the full clock");
    judge(Kvasir::Clocks::onVerifiedFullClock(),
          "onVerifiedFullClock(): the registers' word, no count");
    judge(Kvasir::Clocks::xipTimingTrusted(), "xipTimingTrusted(): the registers' word, no count");
    judge(!Degraded::report().slowFlash, "the flash on its full timing");
#ifdef KVASIR_CHIP_RP2350
    using Freqa  = Kvasir::Peripheral::ROSC::Registers<>::FREQA;
    auto const r = apply(read(Freqa::ds0_random), read(Freqa::ds1_random));   // one load
    judge(get<0>(r) == 0U && get<1>(r) == 0U,
          "the ROSC's randomisation off all the same (roscRandomisationOff)");
#endif
    UC_LOG_I("CLKOFF|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{std::chrono::milliseconds{500},
                           Clock::now() + std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
