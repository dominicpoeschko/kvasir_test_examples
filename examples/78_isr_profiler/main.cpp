// 78_isr_profiler: the SDK's ISR profiler. Two TIMER0 alarms interrupt at different rates -
// a light 1 ms tick and a 10 ms one whose work grows and shrinks - and the profiler times
// every entry of both with the DWT cycle counter. Once a second the loop logs, per profiled
// interrupt, how often it ran and how long it took.
//
// What it shows
//   - Kvasir::Startup::IsrProfiling<Policy> (kvasir/StartUp/IsrProfiler.hpp): one more entry in
//     the Startup list; the chosen vectors of the table become a wrapper that reads the cycle
//     counter before and after the handler. Nothing in the handlers changes. The counter starts
//     in the entry's preEnableRuntimeInit, before the NVIC is enabled.
//   - ProfileIndicesPolicy<Irq...>: which interrupts get the wrapper (here the two alarms'
//     lines, taken from the drivers, not typed as numbers); ProfileAllPolicy wraps every one
//   - isrProfiles<Startup>(): one IsrProfileSnapshot per wrapped interrupt - calls, the interval
//     between entries and the time inside, each min / average / max - in core cycles, put
//     back into a std::chrono duration of the core clock before they are logged
//   - DWT CYCCNT is the time source, which the RP2040's Cortex-M0+ does not have: RP2350 only
#include "Board.hpp"
#include "Periodic.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <ratio>

using namespace std::chrono_literals;

using Clock   = HW::TimerClock;
using Systick = HW::SystickClock;

namespace Alarms {
void onTick();   // alarm 0: every tickPeriod, a few loads and stores
void onWork();   // alarm 1: every WorkPeriod, a busy loop of changing length
}   // namespace Alarms

using TickAlarm = Kvasir::Timer::Alarm<Clock, 0, &Alarms::onTick>;
using WorkAlarm = Kvasir::Timer::Alarm<Clock, 1, &Alarms::onWork>;

// The two alarms' interrupt lines, from the drivers themselves.
using Policy = Kvasir::Startup::ProfileIndicesPolicy<TickAlarm::Irq{}, WorkAlarm::Irq{}>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Systick,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         TickAlarm,
                                         WorkAlarm,
                                         Kvasir::Startup::IsrProfiling<Policy>>;

namespace {
constexpr auto tickPeriod = 1ms;
constexpr auto workPeriod = 10ms;
constexpr auto logPeriod  = 1s;

// The profiler counts core cycles; as a duration they print with their unit. The core
// clock is HW::clockSpeedValue, so one cycle is 1 / clockSpeedValue s.
using Cycles = std::chrono::duration<std::uint32_t, std::ratio<1, HW::clockSpeedValue>>;

// The work handler's loop runs 0 .. MaxWorkSteps - 1 iterations, one more each time, so its
// duration sweeps a range and min, average and max come apart.
constexpr std::uint32_t maxWorkSteps = 200;

std::atomic<std::uint32_t> ticks{0};
std::atomic<std::uint32_t> workSum{0};    // what the busy loop computes, so it is not removed
Clock::time_point          nextTick{};    // after main()'s first arm, the tick handler's alone
Clock::time_point          nextWork{};    // same for the work handler
std::uint32_t              workSteps{};   // the work handler's alone

constexpr auto ticksPerToggle = static_cast<std::uint32_t>(500ms / tickPeriod);
static_assert(500ms % tickPeriod == 0ms,
              "the LED period must be whole ticks");
}   // namespace

namespace Alarms {
void onTick() {
    auto const n = ticks.fetch_add(1, std::memory_order_relaxed) + 1;
    if(n % ticksPerToggle == 0) { apply(toggle(HW::Pin::led{})); }
    nextTick += tickPeriod;
    TickAlarm::arm(nextTick);
}

void onWork() {
    std::uint32_t sum = 0;
    for(std::uint32_t i = 0; i != workSteps; ++i) {
        sum = sum * 31 + i;
        asm volatile("" : "+r"(sum));   // one iteration per step, not folded away
    }
    workSum.fetch_add(sum, std::memory_order_relaxed);
    workSteps = (workSteps + 1) % maxWorkSteps;
    nextWork += workPeriod;
    WorkAlarm::arm(nextWork);
}
}   // namespace Alarms

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "78_isr_profiler: alarm 0 every {}, alarm 1 every {} with 0..{} loop steps; "
      "profiled interrupts {} and {}, core clock {} Hz",
      tickPeriod,
      workPeriod,
      maxWorkSteps - 1,
      TickAlarm::Irq::value,
      WorkAlarm::Irq::value,
      HW::clockSpeedValue);

    nextTick = Clock::now() + tickPeriod;
    nextWork = Clock::now() + workPeriod;
    TickAlarm::arm(nextTick);
    WorkAlarm::arm(nextWork);

    HW::Every<Clock> log{logPeriod, Clock::now() + logPeriod};
    while(true) {
        if(log.due()) {
            // Since boot: the profiler never resets, so the averages settle and the
            // extremes stay.
            for(auto const& p : Kvasir::Startup::isrProfiles<Startup>()) {
                UC_LOG_I(
                  "irq {}: {} calls, every {} / {} / {}, inside {} / {} / {} "
                  "(min / avg / max)",
                  p.isrIndex,
                  p.callCount,
                  std::chrono::duration_cast<std::chrono::microseconds>(
                    Cycles{p.minIntervalCycles}),
                  std::chrono::duration_cast<std::chrono::microseconds>(
                    Cycles{p.avgIntervalCycles}),
                  std::chrono::duration_cast<std::chrono::microseconds>(
                    Cycles{p.maxIntervalCycles}),
                  std::chrono::duration_cast<std::chrono::nanoseconds>(Cycles{p.minDurationCycles}),
                  std::chrono::duration_cast<std::chrono::nanoseconds>(Cycles{p.avgDurationCycles}),
                  std::chrono::duration_cast<std::chrono::nanoseconds>(
                    Cycles{p.maxDurationCycles}));
            }
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
