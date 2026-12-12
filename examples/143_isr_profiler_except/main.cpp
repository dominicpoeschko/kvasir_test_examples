// 143_isr_profiler_except: the ISR profiler with an exclusion list (Kvasir::Startup::ProfileAllExceptPolicy,
// kvasir/StartUp/IsrProfiler.hpp). 78's two TIMER0 alarms - a light 1 ms tick and a 10 ms one with changing work -
// and a policy that wraps every installed vector except the 1 ms tick. After two seconds the example reads the
// profiles once and judges them: PROFILE|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Startup::IsrProfiling<ProfileAllExceptPolicy<TickAlarm::Irq{}>>, a Startup list entry: every vector with a handler is timed (the cycle counter read before
//     and after), except the ones listed - the hot path that should not pay for the wrapper, here the 1 ms tick
//   - isrProfiles<Startup>() then has a row for each wrapped vector (isrProfiledCount<Startup> of them); the tick's
//     index has none
//   - what it costs: the statistics RAM per wrapped vector (the README has the numbers from llvm-nm -S)
//   - DWT CYCCNT is the time source, which the RP2040's Cortex-M0+ does not have: RP2350 only, like 78
#include "Board.hpp"
#include "Periodic.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <ratio>
#include <string_view>

using namespace std::chrono_literals;

using Clock   = HW::TimerClock;
using Systick = HW::SystickClock;

namespace Alarms {
void onTick();   // alarm 0: every tickPeriod, a few loads and stores - not profiled
void onWork();   // alarm 1: every WorkPeriod, a busy loop of changing length - profiled
}   // namespace Alarms

using TickAlarm = Kvasir::Timer::Alarm<Clock, 0, &Alarms::onTick>;
using WorkAlarm = Kvasir::Timer::Alarm<Clock, 1, &Alarms::onWork>;

// everything but the tick, named through its driver
using Policy = Kvasir::Startup::ProfileAllExceptPolicy<TickAlarm::Irq{}>;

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
constexpr auto runFor     = 2s;

using Cycles = std::chrono::duration<std::uint32_t, std::ratio<1, HW::clockSpeedValue>>;

constexpr std::uint32_t maxWorkSteps = 200;

std::atomic<std::uint32_t> ticks{0};
std::atomic<std::uint32_t> works{0};
std::atomic<std::uint32_t> workSum{0};
Clock::time_point          nextTick{};
Clock::time_point          nextWork{};
std::uint32_t              workSteps{};

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("PROFILE|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

namespace Alarms {
void onTick() {
    auto const n = ticks.fetch_add(1, std::memory_order_relaxed) + 1;
    if(n % 500 == 0) { apply(toggle(HW::Pin::led{})); }
    nextTick += tickPeriod;
    TickAlarm::arm(nextTick);
}

void onWork() {
    std::uint32_t sum = 0;
    for(std::uint32_t i = 0; i != workSteps; ++i) {
        sum = sum * 31 + i;
        asm volatile("" : "+r"(sum));
    }
    workSum.fetch_add(sum, std::memory_order_relaxed);
    works.fetch_add(1, std::memory_order_relaxed);
    workSteps = (workSteps + 1) % maxWorkSteps;
    nextWork += workPeriod;
    WorkAlarm::arm(nextWork);
}
}   // namespace Alarms

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "143_isr_profiler_except: every vector profiled except irq {} (the {} tick); {} wrapped",
      TickAlarm::Irq::value,
      tickPeriod,
      Kvasir::Startup::isrProfiledCount<Startup>);

    nextTick = Clock::now() + tickPeriod;
    nextWork = Clock::now() + workPeriod;
    TickAlarm::arm(nextTick);
    WorkAlarm::arm(nextWork);

    auto const until = Clock::now() + runFor;
    while(Clock::now() < until) {
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }

    bool          tickRow   = false;
    std::uint32_t workCalls = 0;
    for(auto const& p : Kvasir::Startup::isrProfiles<Startup>()) {
        if(p.isrIndex == TickAlarm::Irq::value) { tickRow = true; }
        if(p.isrIndex == WorkAlarm::Irq::value) { workCalls = p.callCount; }
        if(p.callCount != 0) {
            UC_LOG_I(
              "PROFILE|ROW|irq {}|{} calls|every {} / {} / {}|inside {} / {} / {} (min / avg / "
              "max)",
              p.isrIndex,
              p.callCount,
              std::chrono::duration_cast<std::chrono::microseconds>(Cycles{p.minIntervalCycles}),
              std::chrono::duration_cast<std::chrono::microseconds>(Cycles{p.avgIntervalCycles}),
              std::chrono::duration_cast<std::chrono::microseconds>(Cycles{p.maxIntervalCycles}),
              std::chrono::duration_cast<std::chrono::nanoseconds>(Cycles{p.minDurationCycles}),
              std::chrono::duration_cast<std::chrono::nanoseconds>(Cycles{p.avgDurationCycles}),
              std::chrono::duration_cast<std::chrono::nanoseconds>(Cycles{p.maxDurationCycles}));
        }
    }
    judge(Kvasir::Startup::isrProfiledCount<Startup> > 1, "more than one vector wrapped");
    judge(!tickRow, "the excluded tick has no row");
    judge(ticks.load() >= 1900, "the tick ran unprofiled");
    auto const w = works.load();
    judge(workCalls != 0 && workCalls <= w && workCalls + 2 >= w,
          "the work alarm's row counts its calls");
    UC_LOG_I("PROFILE|DONE|ok={}|fail={}|ticks={}|work calls={}",
             ok,
             fail,
             ticks.load(),
             workCalls);

    // a clock read in the loop: a loop of StackProtector::turn() alone may be assumed to end (no side effect)
    while(true) {
        (void)Clock::now();
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
