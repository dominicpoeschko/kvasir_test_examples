// 01_blink: the smallest Kvasir program. The red LED on GPIO7 toggles twice a second.
//
// What it shows
//   - a pin configuration (HW::PinConfig) and the Startup list that applies it at boot
//   - driving a pin with apply(set/clear/toggle(pin))
//   - a non-blocking main loop scheduled on a std::chrono clock (Clock::now())
//   - Kvasir::Startup::Start<Startup>, which turns the Startup list into the reset handler, vector table and main
#include "Board.hpp"

#include <chrono>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

namespace HW {
// The pins this example touches. `makeOutput(pin)` expands to the register writes that make
// GPIO7 a push-pull output driven low; Startup applies them in its pin-config phase. The
// board's other pins stay in their reset state (isolated inputs).
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeOutput(Pin::led{}));
};
}   // namespace HW

// The application's clock. SysTick counts the 150 MHz core clock into a 64-bit time_point;
// Clock::now() is what every "do this every N ms" in the examples is built on.
using Clock = HW::SystickClock;

// The Startup list: what runs at boot, in phases (reset release, pin config, peripheral config,
// interrupt config, enable), and what installs interrupt handlers. The order in the list is the
// order within each phase. Every example ends with one of these.
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig>;

namespace {
// The one number this example has. A length of time is a std::chrono duration; the log
// prints it with its unit, so no format string has to say "ms".
constexpr auto period = 500ms;
}   // namespace

int main() {
    // Every example's first line: which board, chip and clock this image was built for
    // (common/Board.hpp), so a log from the wrong tree says so before anything else.
    HW::logBoardBanner();

    // The GPIO number comes from the pin type, not from a literal that a board change
    // would leave wrong.
    UC_LOG_I("01_blink: LED on GPIO{} toggles every {}",
             Kvasir::Io::pinNumber(HW::Pin::led{}),
             period);

    auto next = Clock::now() + period;

    while(true) {
        // The loop never blocks: it polls the clock and does its work when the deadline has
        // passed. Two dialects exist for the next deadline. Catch-up, `next += Period`, keeps
        // the average rate exact: a late iteration is followed by an earlier one, and a long
        // stall by a burst. Restart-from-now, `next = now + Period`, never bursts but lets
        // the schedule drift by however late the loop was. The other examples spell the two
        // as `Kvasir::Every<Clock>::due()` and `skipTo(now)` (kvasir/Util/Periodic.hpp); this one
        // writes catch-up out by hand because it is the first.
        if(Clock::now() >= next) {
            next += period;
            apply(toggle(HW::Pin::led{}));
            // The explicit forms: apply(set(HW::Pin::led{})) / apply(clear(HW::Pin::led{})).
        }

        // A blocking wait exists too - Clock::delay<std::chrono::milliseconds, 500>() - but
        // a loop built on it cannot do anything else while it waits.

        // Checks the stack canary and logs once if the stack ever ran lower than before.
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
