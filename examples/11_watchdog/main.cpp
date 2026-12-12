// 11_watchdog: a one-second watchdog. The loop feeds it while blinking fast; after ten
// seconds it stops feeding, the chip resets, and the boot log says why.
//
// What it shows
//   - Kvasir::Watchdog<Config>: the timeout as a std::chrono duration, the tick divider
//     computed at compile time from clk_ref (the crystal), armed by the Startup list
//   - feed() from the loop, at a period a static_assert holds under the timeout;
//     Kvasir::PM::resetCause() and Watchdog::causedReset() at boot
//   - what a watchdog is for: a loop that stalls (here on purpose) is a reset, not a hang
//   - Kvasir::Bootrom::reboot(): the deliberate restart, through the same mechanism
//
// Attached debugger: the watchdog is configured to pause while a core is halted, so a
// breakpoint does not reset the chip from under the debugger.
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// The watchdog's tick generator counts clk_ref - the 12 MHz crystal, not the core clock. A
// `clockSpeed` of the core clock would give a period sixteen times too short, and with the
// clock tree declared (HWConfigCommon.hpp) it does not compile.
struct WatchdogConfig {
    static constexpr auto clockSpeed  = HW::crystalSpeed;
    static constexpr auto overrunTime = 1s;
};

using Watchdog = Kvasir::Watchdog<WatchdogConfig>;

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::Watchdog;
};

namespace {
constexpr auto blinkPeriod = 100ms;
constexpr auto feedPeriod  = 250ms;
constexpr auto linePeriod  = 1s;
constexpr auto stopAfter   = 10s;

// The one relation the whole example rests on: a loop that feeds on time never trips the
// watchdog. Written as a static_assert, a later edit to either number is a build error.
static_assert(feedPeriod < WatchdogConfig::overrunTime,
              "the feed period must be shorter than the watchdog timeout");
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Watchdog>;

int main() {
    HW::logBoardBanner();

    // Why did we start? After the deliberate stall below this reads `watchdog_timer`. (The
    // log printer's attach also resets the chip once, through the watchdog: that one shows as
    // `watchdog_force`. Kvasir::Bootrom::reboot() shows as `watchdog_timer` on the RP2350 - the
    // boot ROM's reboot() arms a 1 ms watchdog - and `watchdog_force` on the RP2040;
    // 89_watchdog_check checks both.)
    auto const cause = Kvasir::PM::resetCause();
    UC_LOG_I("11_watchdog: reset cause {}, watchdog caused it: {}", cause, Watchdog::causedReset());

    UC_LOG_I("feeding a {} watchdog every {} for {}, then stopping",
             WatchdogConfig::overrunTime,
             feedPeriod,
             stopAfter);

    // Three rhythms on one clock reading per turn (common/Periodic.hpp): the blink and the
    // feed from the start, the status line one period in.
    auto const       start = Clock::now();
    HW::Every<Clock> blink{blinkPeriod, start};
    HW::Every<Clock> feed{feedPeriod, start};
    HW::Every<Clock> line{linePeriod, start + linePeriod};

    while(true) {
        auto const now = Clock::now();

        if(blink.due(now)) { apply(toggle(HW::Pin::led{})); }

        if(feed.due(now)) {
            // Reloads the counter to the full period. Feeding less often than the timeout is
            // the whole idea: a stuck loop stops feeding.
            Watchdog::feed();
        }

        if(line.due(now)) {
            auto const remaining
              = std::chrono::duration_cast<std::chrono::seconds>(start + stopAfter - now);
            UC_LOG_I("alive, {} until the loop stalls", remaining);
        }

        if(now >= start + stopAfter) {
            UC_LOG_W("stalling now: no more feeds, the watchdog fires within {}",
                     WatchdogConfig::overrunTime);
            apply(set(HW::Pin::led{}));
            // A stuck loop. Kvasir::Bootrom::reboot() would be the way to restart on purpose.
            while(true) {}
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
