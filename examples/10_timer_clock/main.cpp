// 10_timer_clock: the two clocks Kvasir offers on the RP2350, side by side, and what a
// std::chrono clock is good for on a microcontroller.
//
//   SysTick   per core, counts the 150 MHz core clock (6.7 ns resolution), needs its
//             interrupt to extend the 24-bit hardware counter to 64 bits
//   TIMER0    one for the whole chip, 1 us resolution, 64 bits in hardware, no interrupt;
//             reads the same on both cores
//
// What it shows
//   - both clocks in one Startup list; either one can be "the" Clock of an application
//   - time_point arithmetic and duration_cast, the same as on a PC
//   - measuring something: how long a busy delay really took, how many loop turns fit in
//     a second
//   - Clock::delay(duration): the blocking wait, for the rare place that needs one; the
//     template form delay<Duration, N>() is the same wait with the length as a constant
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <ratio>

using namespace std::chrono_literals;

// This example's clock is TIMER0; SysTick is listed as well so it can be compared (and so
// the log timestamps, which HWConfigCommon.hpp takes from SysTick, keep running).
using Clock   = HW::TimerClock;
using Systick = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Systick,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
// One tick of SysTick, as a duration whose unit *is* the core clock's period: exact, where
// an integer number of nanoseconds would round 6.67 ns down to 6 ns on the 150 MHz build.
// remote_fmt carries the ratio to the host, which prints it as "1[1/150000000]s"; the
// float-rep nanoseconds next to it is the same tick in a unit a reader can picture.
using SystickTick = std::chrono::duration<std::int64_t, std::ratio<1, HW::clockSpeedValue>>;

constexpr auto systickPeriod   = SystickTick{1};
constexpr auto systickPeriodNs = std::chrono::duration<float, std::nano>{systickPeriod};

// How long the two busy delays below run for: a duration, handed to delay() as it is.
constexpr auto delayLength = 500us;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("10_timer_clock: TIMER0 ({}) next to SysTick ({} = {})",
             Clock::duration{1},
             systickPeriod,
             systickPeriodNs);

    // A busy delay on each clock, measured by the other. The two should agree to within a
    // few microseconds. `delay(duration)` takes the length at run time;
    // `delay<std::chrono::microseconds, 500>()` is the constexpr form of the same wait, for
    // a length that is a template argument anyway. `delayUntil(time_point)` waits for an
    // absolute instant.
    {
        auto const s0 = Systick::now();
        Clock::delay(delayLength);
        auto const s1 = Systick::now();
        auto const t0 = Clock::now();
        Systick::delay(delayLength);
        auto const t1 = Clock::now();
        UC_LOG_I(
          "TIMER0 delay of {} measured by SysTick: {}; SysTick delay of {} "
          "measured by TIMER0: {}",
          delayLength,
          std::chrono::duration_cast<std::chrono::microseconds>(s1 - s0),
          delayLength,
          std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0));
    }

    constexpr auto   period = 1s;
    HW::Every<Clock> line{period, Clock::now() + period};
    std::uint32_t    turns  = 0;
    std::uint32_t    second = 0;

    while(true) {
        ++turns;
        if(line.due()) {
            ++second;
            apply(toggle(HW::Pin::led{}));

            // The same instant on both clocks: the two reads are back to back, nothing in
            // between. They start from different zeros (each begins counting when its
            // Startup entry runs), so the difference is a constant offset plus the tiny
            // drift between clk_sys and clk_ref, which share the crystal. A time_point logs
            // as its own time since epoch, unit included: no helper that turns it into a
            // bare number of microseconds first.
            auto const timer = Clock::now();
            auto const sys   = Systick::now();
            UC_LOG_I("second {}: TIMER0 {}, SysTick {}, {} loop turns since the last line",
                     second,
                     timer,
                     sys,
                     turns);
            turns = 0;

            // A time_point's duration is a plain integer underneath: TIMER0's is int64
            // microseconds, so this is exact, not a float.
            auto const uptime
              = std::chrono::duration_cast<std::chrono::seconds>(timer.time_since_epoch());
            UC_LOG_D(
              "uptime {} ({})",
              uptime,
              std::chrono::duration_cast<std::chrono::milliseconds>(timer.time_since_epoch()));
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
