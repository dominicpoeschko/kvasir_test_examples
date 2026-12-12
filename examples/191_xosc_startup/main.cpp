// 191_xosc_startup: when the RP clock init takes the crystal as started. XOSC.STATUS.STABLE is only XOSC.STARTUP.DELAY
// running out - nothing in the XOSC looks at the oscillation - so a crystal that builds up slowly after a power-on or a
// RUN-pin reset can be switched to before it runs. The hook Kvasir::Clocks::XoscStartupConfig picks what the init
// waits for: XoscMeasured (the default) counts clk_xosc against clk_ref on the ROSC with the frequency counter until the
// counts agree, XoscDelay waits a long startup delay alone. This image names its own measured config (stricter than
// the default) through the hook and checks at every boot what the init did with it.
//
// The board's probe drives the reset pin (`kvasir_bench.py reset <build> <target> --line`): each such boot starts the
// crystal cold. A plain `kvasir_bench.py reset` (SYSRESETREQ) keeps the crystal running and shows nothing of it.
//
// What it shows
//   - the hook `Kvasir::Clocks::XoscStartupConfig<Kvasir::Tag::User>` with a config derived from
//     `Kvasir::Clocks::XoscMeasured` (agree, toleranceShift, interval, maxCounts, startupMs)
//   - XOSC.STARTUP.DELAY as the config's startupMs gives it, in 256 crystal periods (pico-sdk's formula)
//   - Kvasir::Clocks::initResult() `ok` after the measured start, clk_sys and the crystal at their frequencies
//   - ClockSettings::crystalStarted() at run time, clk_ref on the crystal: true without a count, the crystal left on
//   - Chip::XoscStableBoundFor<startupMs>: the STABLE wait's bound, three times the delay and never under 100 ms
//   - Clocks::lastInitCrystalCheck(): this boot's check in its own terms - how many reads STABLE took, how many counts,
//     the worst step between two of them against the tolerance, split at the run that settled the check (the counts
//     before it discarded: a crystal still starting up shows there) (204_clock_tree_checks shows the rest of the record)
#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/ClockOutput.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// Stricter than the default: eight counts in a row within 1/512, a 2 ms startup delay before the first.
struct Xosc : Kvasir::Clocks::XoscMeasured {
    static constexpr std::uint32_t startupMs      = 2;
    static constexpr std::uint32_t agree          = 8;
    static constexpr std::uint32_t toleranceShift = 9;
};

template<>
struct Kvasir::Clocks::XoscStartupConfig<Kvasir::Tag::User> {
    using type = Xosc;
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using Fc   = Kvasir::Clocks::FrequencyCounter<HW::crystalSpeed>;
using XOSC = Kvasir::Peripheral::XOSC::Registers<>;
using Clk  = Kvasir::Peripheral::CLOCKS::Registers<>;

int ok   = 0;
int fail = 0;

void check(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("XOSC|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("XOSC|CHECK|{}|FAIL", what);
    }
}

// pico-sdk hardware_xosc: ((XOSC_HZ / 1000) + 128) / 256 per ms (XOSC.STARTUP.DELAY in 256 crystal periods, RP2040
// datasheet Table 263, RP2350 XOSC STARTUP)
constexpr std::uint32_t expectedDelay = ((HW::crystalSpeed / 1'000 + 128) / 256) * Xosc::startupMs;

bool within(std::uint32_t khz,
            std::uint32_t want) {
    return khz > want - want / 100U && khz < want + want / 100U;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const delay  = get<0>(apply(read(XOSC::STARTUP::delay)));
    auto const result = Kvasir::Clocks::initResult();
    UC_LOG_I(
      "XOSC|BOOT|reset {}|STARTUP.DELAY {} ({} ms)|agree {} within 1/{}|initResult {}|STABLE bound "
      "{} polls",
      Kvasir::PM::resetCause(),
      delay,
      Xosc::startupMs,
      Xosc::agree,
      1U << Xosc::toleranceShift,
      Kvasir::Clocks::name(result),
      Kvasir::Chip::XoscStableBoundFor<Xosc::startupMs>::polls);

    check(delay == expectedDelay, "STARTUP.DELAY is the hook's startupMs");
    check(result == Kvasir::Clocks::InitResult::ok,
          "the clock init finished on the measured crystal");
    // the check's record: a cold crystal may need more counts than `agree` before they settle
    auto const record = Kvasir::Clocks::lastInitCrystalCheck();
    if(record) {
        UC_LOG_I(
          "XOSC|RECORD|{}|STABLE after {} reads|{} counts, best run {}|worst step {} on {} "
          "(tolerance {})",
          Kvasir::Clocks::name(record->outcome),
          record->stablePolls,
          record->counts,
          record->bestRun,
          record->worstStep,
          record->worstStepFrom,
          record->worstStepFrom >> record->toleranceShift);
        UC_LOG_I("XOSC|SPLIT|in the settled run {} on {}|before it {} on {}|{} count(s) discarded",
                 record->worstStepSettled,
                 record->worstStepSettledFrom,
                 record->worstStepBeforeSettled,
                 record->worstStepBeforeSettledFrom,
                 record->countsDiscarded);
    }
    check(record && record->outcome == Kvasir::Clocks::CrystalCheck::Outcome::settled
            && record->agree == Xosc::agree && record->toleranceShift == Xosc::toleranceShift,
          "the boot's record: settled, with the hook's agree and tolerance");
    check(record && record->countsDiscarded == record->counts - record->agree
            && record->worstStep
                 == (record->worstStepSettled > record->worstStepBeforeSettled
                       ? record->worstStepSettled
                       : record->worstStepBeforeSettled),
          "the record's worst step split at the settled run, the counts before it discarded");

    auto const sysKhz  = Fc::measure(Kvasir::Clocks::Source::clkSys).khz;
    auto const xoscKhz = Fc::measure(Kvasir::Clocks::Source::xosc).khz;
    UC_LOG_I("XOSC|FREQ|clk_sys {} kHz|clk_xosc {} kHz", sysKhz, xoscKhz);
    check(within(sysKhz, static_cast<std::uint32_t>(HW::clockSpeedValue / 1'000)),
          "clk_sys at its frequency");
    check(within(xoscKhz, static_cast<std::uint32_t>(HW::crystalSpeed / 1'000)),
          "the crystal at its frequency");

    // clk_ref runs on the crystal now: nothing to count it against, and it must stay on
    check(HW::ClockSettings::crystalStarted(), "crystalStarted() with clk_ref on the crystal");
    check(get<0>(apply(read(XOSC::STATUS::enabled))) != 0
            && get<0>(apply(read(XOSC::STATUS::stable))) != 0,
          "the crystal still enabled and stable");
    UC_LOG_I("XOSC|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms, Clock::now() + 500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
