// 23_timer_alarm: hardware timer alarms. Alarm 0 of TIMER0 fires every millisecond and keeps
// a tick count and the LED; alarm 1 is a one-shot the loop arms, to measure how late an
// interrupt runs. pico-examples' hello_timer and periodic_sampler.
//
// What it shows
//   - Kvasir::Timer::Alarm<TimerClock, N, &handler> (chip/rp_common/Timer.hpp): one of the
//     block's four comparators as a Startup-list peripheral with its own interrupt line
//   - a periodic interrupt by re-arming from the handler at `last + period`, so the period
//     has no drift; an arm in the past fires at once, so a late handler catches up
//   - armIn(duration) / arm(time_point) / disarm() from the loop
//   - measuring interrupt latency with the same clock the alarm runs on: the handler
//     compares the counter with the comparator word the loop armed, which crosses to it
//     as one 32-bit atomic, the way every lateness figure crosses back
#include "Board.hpp"
#include "Periodic.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Rollover.hpp>
#include <ratio>

using namespace std::chrono_literals;

// TIMER0 is the alarms' counter; SysTick stays in the list for the log timestamps.
using Clock   = HW::TimerClock;
using Systick = HW::SystickClock;

namespace Alarms {
void onTick();      // alarm 0, periodic
void onOneShot();   // alarm 1, armed by the loop
}   // namespace Alarms

using TickAlarm    = Kvasir::Timer::Alarm<Clock, 0, &Alarms::onTick>;
using OneShotAlarm = Kvasir::Timer::Alarm<Clock, 1, &Alarms::onOneShot>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Systick,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         TickAlarm,
                                         OneShotAlarm>;

namespace {
constexpr auto tickPeriod = 1ms;

// The LED toggles every half second: a duration, and the tick count it amounts to is
// derived from the two periods, not typed a second time. The division is asserted exact.
constexpr auto ledTogglePeriod = 500ms;
static_assert(ledTogglePeriod % tickPeriod == 0ms,
              "the LED period must be whole ticks");
constexpr auto ticksPerToggle = static_cast<std::uint32_t>(ledTogglePeriod / tickPeriod);

constexpr auto logPeriod = 1s;
constexpr auto oneShotIn = 250ms;
constexpr auto rearmIn   = 100ms;

// Lateness is carried between the handler and the loop through a 32-bit atomic - the only
// width the core loads and stores without a lock - but it stays a duration on both sides:
// the atomic holds the rep, and every use puts the type straight back on.
using Lateness = std::chrono::duration<std::int32_t, std::micro>;

// The comparator counts the timer's own unit, so a difference of two comparator words is a
// Lateness without conversion.
static_assert(std::ratio_equal_v<Clock::period,
                                 Lateness::period>,
              "the timer counts microseconds, the unit Lateness is written in");

std::atomic<Lateness::rep> worstTickLate{0};   // this second's, the loop resets it
std::atomic<std::uint32_t> ticks{0};
// main() arms the first tick before any can fire; from then on the handler is the only
// writer and reader, so this stays a plain time_point of the clock's full width.
Clock::time_point nextTick{};

std::atomic<bool>          oneShotFired{false};
std::atomic<Lateness::rep> oneShotLate{0};
// The one-shot's deadline, from the loop to the handler, as the comparator's own word: the
// low 32 bits of the time_point, which is what arm() writes into ALARM1. A 64-bit
// time_point would cross in two halves; this crosses in one load and store.
std::atomic<std::uint32_t> oneShotTarget{0};

/// The comparator word of a deadline: what Alarm::arm() writes.
constexpr std::uint32_t comparatorWord(Clock::time_point t) {
    return static_cast<std::uint32_t>(t.time_since_epoch().count());
}

/// How far now() is past a deadline, in the 32-bit unit the atomics carry.
Lateness lateness(Clock::time_point deadline) {
    return std::chrono::duration_cast<Lateness>(Clock::now() - deadline);
}

/// The same from a comparator word: the counter's low word minus the target, which is the
/// signed distance as long as it is under half a wrap (35 minutes).
Lateness lateness(std::uint32_t target) {
    using Word = Kvasir::Rollover<std::uint32_t>;
    return Lateness{Word{comparatorWord(Clock::now())} - Word{target}};
}
}   // namespace

namespace Alarms {
void onTick() {
    // How late are we? The comparator matched at nextTick; the difference to now is the
    // interrupt latency plus whatever the core was doing with interrupts masked.
    auto const late = lateness(nextTick);
    if(late.count() > worstTickLate.load(std::memory_order_relaxed)) {
        worstTickLate.store(late.count(), std::memory_order_relaxed);
    }
    auto const n = ticks.fetch_add(1, std::memory_order_relaxed) + 1;
    if(n % ticksPerToggle == 0) { apply(toggle(HW::Pin::led{})); }

    // Re-arm from the previous deadline, not from now: no drift. arm() takes a time_point
    // of the clock and truncates it to the comparator's 32 bits itself, so the counter's
    // wrap needs no arithmetic here.
    nextTick += tickPeriod;
    TickAlarm::arm(nextTick);
}

void onOneShot() {
    oneShotLate.store(lateness(oneShotTarget.load(std::memory_order_relaxed)).count(),
                      std::memory_order_relaxed);
    oneShotFired.store(true, std::memory_order_release);
}
}   // namespace Alarms

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "23_timer_alarm: TIMER0 alarm 0 every {} (LED every {}), alarm 1 one-shot from the loop",
      tickPeriod,
      ledTogglePeriod);

    // The first tick, one period from now. Everything after that is the handler's.
    nextTick = Clock::now() + tickPeriod;
    TickAlarm::arm(nextTick);

    HW::Every<Clock> log{logPeriod, Clock::now() + logPeriod};
    auto             nextArm   = Clock::now() + rearmIn;   // RearmIn after the last one fired
    std::uint32_t    lastTicks = 0;
    std::uint32_t    oneShots  = 0;
    Lateness         worstShot{};

    while(true) {
        // A one-shot: arm, and wait for the flag. armIn(duration) is "this many from now";
        // arm(time_point) takes an absolute time of the same clock, which is what the
        // handler measures against, so the deadline is computed once and both the
        // comparator and the atomic get the very same word.
        if(!OneShotAlarm::armed() && !oneShotFired.load(std::memory_order_acquire)
           && Clock::now() >= nextArm)
        {
            auto const due = Clock::now() + oneShotIn;
            oneShotTarget.store(comparatorWord(due), std::memory_order_relaxed);
            OneShotAlarm::arm(due);
        }
        if(oneShotFired.exchange(false)) {
            ++oneShots;
            Lateness const late{oneShotLate.load(std::memory_order_relaxed)};
            if(late > worstShot) { worstShot = late; }
            nextArm = Clock::now() + rearmIn;
        }

        if(log.due()) {
            auto const n = ticks.load(std::memory_order_relaxed);
            // The tick figure is this second's (the exchange resets it); the one-shot
            // figure is since boot.
            UC_LOG_I(
              "{} ticks this second ({} total), worst tick latency {} this second | {} "
              "one-shots, worst latency {} since boot",
              n - lastTicks,
              n,
              Lateness{worstTickLate.exchange(0, std::memory_order_relaxed)},
              oneShots,
              worstShot);
            lastTicks = n;
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
