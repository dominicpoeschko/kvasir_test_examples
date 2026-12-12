// 104_deadline_executor: a main loop that sleeps (Kvasir::Executor, kvasir/Runtime/Executor.hpp). Several timed things
// share TIMER0 alarm 3 through the executor; the loop runs Startup::runTurn<MainLoop>() and sleeps in WFE until the
// earliest deadline. Judges itself after RunFor: EXEC|DONE|ok=..|fail=..
//
// What it shows
//   - N timers on one comparator, the callbacks in the main loop (thread mode): Exec::Timer, in(), every()
//   - periodic work declared in a type: Extend<Hook::Periodic<heartbeatPeriod>, &fn> (a chrono duration) +
//     Exec::adopt<Startup>(), which also names the main-loop functions that would keep it awake
//   - Repeat::catchUp vs skip after a deliberate 40 ms stall of the loop
//   - Exec::post(Deferred) from alarm 0's ISR every 7 ms: the work runs in the loop
//   - Startup::runTurn + Exec::sleep: turns stay near wakes, the loop sleeps most of the time
//   - ExecutorReport: worst lateness and sleep share once a second
//   - whether SysTick counts while the core sleeps in WFE (the TIMER does): both clocks across the run
#include "Board.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/Executor.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::TimerClock;

struct ExecConfig {
    using Clock = HW::TimerClock;
    using Wake  = Kvasir::Timer::Alarm<HW::TimerClock, 3, &Kvasir::noWork>;
};

using Exec = Kvasir::Executor<ExecConfig>;

namespace Ticks { void onTick(); }   // namespace Ticks

using TickAlarm = Kvasir::Timer::Alarm<HW::TimerClock, 0, &Ticks::onTick>;

constexpr auto heartbeatPeriod = 250ms;
constexpr auto reportPeriod    = 1s;
constexpr auto runFor          = 3s;
constexpr auto fastPeriod      = 10ms;
constexpr auto isrPeriod       = 7ms;
constexpr auto stallAt         = 1s;
constexpr auto stallFor        = 40ms;

namespace {
std::uint32_t volatile heartbeats   = 0;
std::uint32_t volatile catchUps     = 0;
std::uint32_t volatile skips        = 0;
std::uint32_t volatile deferredRuns = 0;
std::uint32_t volatile isrPosts     = 0;
Clock::time_point start{};
Clock::duration   worstLateOutsideStall{};

Exec::Timer    catchUp{[] {
    // lateness on the 10 ms grid, measured here, outside the stall's window
    auto const now  = Clock::now();
    auto const due  = start + fastPeriod * catchUps;
    catchUps        = catchUps + 1;
    auto const late = now - due;
    if(now - start < stallAt || now - start > stallAt + stallFor + 20ms) {
        worstLateOutsideStall = std::max(worstLateOutsideStall, Clock::duration{late});
    }
}};
Exec::Timer    skipper{[] { skips = skips + 1; }};
Exec::Timer    stall{[] {
    auto const until = Clock::now() + stallFor;
    while(Clock::now() < until) {}
}};
Exec::Deferred fromIsr{[] { deferredRuns = deferredRuns + 1; }};
}   // namespace

namespace Ticks {
void onTick() {
    isrPosts = isrPosts + 1;
    Exec::post(fromIsr);
    TickAlarm::armIn(isrPeriod);
}
}   // namespace Ticks

struct Heartbeat {
    static void tick() {
        heartbeats = heartbeats + 1;
        apply(toggle(HW::Pin::led{}));
    }

    using Extends
      = Kvasir::Startup::Extend<Kvasir::Hook::Periodic<heartbeatPeriod>, &Heartbeat::tick>;
};

using Report = Kvasir::ExecutorReport<Exec, reportPeriod>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         HW::SystickClock,
                                         HW::TimerClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         ExecConfig::Wake,
                                         TickAlarm,
                                         Exec,
                                         Report,
                                         Heartbeat>;

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("EXEC|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "104_deadline_executor: timers on TIMER0 alarm 3, heartbeat {}, {} catch-up and skip, ISR "
      "post every {}",
      heartbeatPeriod,
      fastPeriod,
      isrPeriod);
    Exec::adopt<Startup>();
    start               = Clock::now();
    auto const sysStart = HW::SystickClock::now();
    Exec::every(catchUp, fastPeriod, Kvasir::Repeat::catchUp, start);
    Exec::every(skipper, fastPeriod, Kvasir::Repeat::skip, start);
    Exec::in(stall, stallAt);
    TickAlarm::armIn(isrPeriod);

    std::uint32_t turns = 0;
    while(Clock::now() - start < runFor) {
        Exec::sleep(Startup::runTurn<Kvasir::Hook::MainLoop>());
        ++turns;
    }
    TickAlarm::disarm();
    auto const ran           = Clock::now() - start;
    auto const sysRan        = HW::SystickClock::now() - sysStart;
    auto const total         = Report::total();
    auto const sleptPermille = static_cast<std::uint32_t>(
      (std::chrono::duration_cast<std::chrono::microseconds>(total.slept).count() * 1000)
      / std::max<std::int64_t>(
        1,
        std::chrono::duration_cast<std::chrono::microseconds>(total.slept + total.awake).count()));
    UC_LOG_I(
      "EXEC|catchUp {} skip {} (missed {}) heartbeat {} deferred {}/{} turns {} wakes {} slept "
      "{}.{}%",
      catchUps,
      skips,
      skipper.missed(),
      heartbeats,
      deferredRuns,
      isrPosts,
      turns,
      total.wakes,
      sleptPermille / 10,
      sleptPermille % 10);
    UC_LOG_I("EXEC|CLOCKS|timer {}|systick {}",
             std::chrono::duration_cast<std::chrono::microseconds>(ran),
             std::chrono::duration_cast<std::chrono::microseconds>(sysRan));

    auto const expected = static_cast<std::uint32_t>(runFor / fastPeriod);
    judge(catchUps + 1 >= expected && catchUps <= expected + 1,
          "catchUp ran every 10 ms period, the stall's too");
    judge(skips + skipper.missed() + 1 >= catchUps && skips + skipper.missed() <= catchUps + 1
            && skipper.missed() >= 3,
          "skip ran once after the stall and counted the missed periods");
    auto const beats = static_cast<std::uint32_t>(runFor / heartbeatPeriod);
    judge(heartbeats + 1 >= beats && heartbeats <= beats + 1,
          "Hook::Periodic<250ms> through adopt()");
    // the posts during the stall coalesce: one run for up to StallFor / IsrPeriod + 1 of them
    judge(deferredRuns <= isrPosts && deferredRuns + stallFor / isrPeriod + 2 >= isrPosts
            && isrPosts >= 400,
          "the ISR's posts ran in the loop (coalesced only while it stalled)");
    judge(worstLateOutsideStall < 2ms, "worst lateness outside the stall under 2 ms");
    judge(sleptPermille > 500 && turns < 4 * (total.wakes + 1),
          "the loop sleeps; turns stay near wakes");
    UC_LOG_I("EXEC|DONE|ok={}|fail={}", ok, fail);

    while(true) { Exec::sleep(Startup::runTurn<Kvasir::Hook::MainLoop>()); }
}

template struct Kvasir::Startup::Start<Startup>;
