// 131_health_deferred: a health supervisor serviced from a timer interrupt, its recoveries run by the main loop
// (Kvasir::Health, a Supervisor Config's `deferRecoveries`). The interrupt keeps judging while the main loop hangs,
// so a hung loop is a starved check with a name like any other - 98_health_watchdog's hang leaves no record. A tour
// across four boots: each boot sets something off and the next boot judges what the records say. Judges itself:
// DEFER|DONE|ok=..|fail=..
//
// What it shows
//   - `deferRecoveries = true` in the Supervisor Config: service() runs in a 10 ms TIMER alarm interrupt and only
//     REQUESTS a recovery ("recovery 1 of 2 requested"); Supervisor::runRecoveries() in a main-loop entry runs it -
//     in thread mode, as onStarved's contract wants (IPSR read inside it), and the request is pending in between
//     (pendingRecoveries())
//   - a check on the main loop itself ("loop", one beat a turn, no onStarved): a hung loop starves it and the
//     interrupt's StopFeeding names it in the starvation record, announces the reset and lets the watchdog bite
//   - Recovery::cannot from the loop's onStarved escalates at the next service(), not after the recovery window
//   - a hang INSIDE onStarved: the loop stops with it, "loop" starves, and the "KHRV" record names the rung that
//     was running (inProgress)
//   - the budget assert does not apply (the interrupt feeds the watchdog); worstToEscalationMs is unchanged
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

// TIMER0: the alarm's clock, readable from the interrupt and the loop alike
using Clock = HW::TimerClock;

namespace Sim {
// what is wedged; written by main, read by the loop and the recovery
inline std::uint32_t volatile engineWedged = 0;
inline std::uint32_t volatile engineCannot = 0;   // onStarved has no lever
inline std::uint32_t volatile engineHang   = 0;   // onStarved never returns
// what onStarved saw: its exception number (0 = thread mode) and how many calls
inline std::uint32_t volatile ipsrInOnStarved = 0xFFFF'FFFFU;
inline std::uint32_t volatile onStarvedCalls  = 0;
// main-loop turns that found a request pending before runRecoveries() ran it
inline std::uint32_t volatile pendingSeen = 0;
}   // namespace Sim

namespace {
std::uint32_t exceptionNumber() {
    std::uint32_t ipsr{};
    asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    return ipsr & 0x1FFU;
}
}   // namespace

struct EngineHealth {
    static constexpr std::string_view name             = "engine";
    static constexpr auto             maxInterval      = 200ms;
    static constexpr auto             recoveryAttempts = 2;
    static constexpr auto             recoveryWindow   = 300ms;

    static Kvasir::Health::Recovery onStarved(Kvasir::Health::Attempt a) {
        Sim::ipsrInOnStarved = exceptionNumber();
        Sim::onStarvedCalls  = Sim::onStarvedCalls + 1;
        UC_LOG_I("DEFER|CALL|engine|attempt {} of {}", a.n + 1U, a.of);
        if(Sim::engineHang != 0) {
            while(true) {}   // the main loop stops here; the interrupt goes on judging
        }
        if(Sim::engineCannot != 0) { return Kvasir::Health::Recovery::cannot; }
        Sim::engineWedged = 0;   // the "bus reset"
        return Kvasir::Health::Recovery::started;
    }
};

struct LoopHealth {   // no onStarved: a hung main loop escalates at once
    static constexpr std::string_view name        = "loop";
    static constexpr auto             maxInterval = 100ms;
};

namespace Alarms { void onTick(); }   // namespace Alarms

using TickAlarm = Kvasir::Timer::Alarm<Clock, 0, &Alarms::onTick>;

// defined below the supervisor
void runHealthRecoveries();

// the main loop's work: the loop beats every turn, the simulated engine every 20 ms, and the requested recoveries run
struct Work {
    static inline HW::Every<Clock> engineEvery{20ms, Clock::time_point{}};

    static void turn() {
        Kvasir::Health::checkIn<LoopHealth>();
        if(engineEvery.due() && Sim::engineWedged == 0) { Kvasir::Health::checkIn<EngineHealth>(); }
        runHealthRecoveries();
    }

    using Extends = brigand::list<Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &turn>,
                                  Kvasir::Health::Check<EngineHealth>,
                                  Kvasir::Health::Check<LoopHealth>>;
};

struct WatchdogConfig {
    static constexpr auto clockSpeed  = HW::crystalSpeed;
    static constexpr auto overrunTime = std::chrono::milliseconds{500};
    static constexpr bool pauseOnDebug
      = false;   // the printer reads over SWD all the time (89's note)
    static constexpr bool gatedFeed = true;
};

using Watchdog = Kvasir::Watchdog<WatchdogConfig>;

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::Watchdog;
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         HW::SystickClock,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         TickAlarm,
                                         Work>;

struct HealthConfig {
    static constexpr auto period          = 10ms;
    static constexpr bool deferRecoveries = true;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

static_assert(Health::deferRecoveries && Health::budgetBelowTimeout);
// the window and the rungs are the same as without deferRecoveries
static_assert(Health::worstToEscalationMs<EngineHealth>() == 200 + 2 * 300 + 3 * 10 + 500);

void runHealthRecoveries() {
    if(Health::pendingRecoveries() != 0) { Sim::pendingSeen = Sim::pendingSeen + 1; }
    (void)Health::runRecoveries();
}

namespace Alarms {
// the supervisor's turn: an interrupt, so it runs while the main loop hangs
void onTick() {
    Health::service();
    TickAlarm::arm(Clock::now() + 10ms);
}
}   // namespace Alarms

namespace {
enum class Step : std::uint32_t { start, cannot, hang, hangInRecovery, done };

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xDEF0'7E13U;
    static constexpr std::uint32_t expectValue = 0xDEF0'E5C7U;
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  step;   // what the previous boot did
    std::uint32_t                  ok;
    std::uint32_t                  fail;
    std::uint32_t                  wedgedAtMs;   // when the engine was wedged for good
};

[[gnu::section(".noInit")]] Tour volatile tour;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("DEFER|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

std::uint32_t uptimeMs() {
    return static_cast<std::uint32_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
        .count());
}

std::size_t indexOf(std::string_view name) {
    for(std::size_t i = 0; i < Health::n; ++i) {
        if(Health::name(i) == name) { return i; }
    }
    return Health::n;
}

bool starvedCheckIs(std::optional<Kvasir::Health::Starvation> const& s,
                    std::string_view                                 name) {
    return s && s->check < Health::n && Health::name(s->check) == name;
}

void runFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

// run until `done` or `d`; true if done
template<typename F>
bool runUntil(std::chrono::milliseconds d,
              F&&                       done) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {
        Startup::run<Kvasir::Hook::MainLoop>();
        if(done()) { return true; }
    }
    return false;
}

[[noreturn]] void idle() {
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}
}   // namespace

int main() {
    // a watchdog reset leaves the RP2350's watchdog enabled; nothing may bite before the supervisor runs
    Health::holdOff();
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    // what the records say, before logReport() takes them
    auto const starvation = Kvasir::Health::lastStarvation.load();
    auto const recoveries = Kvasir::Health::lastRecovery.load();
    Health::logReport();
    bool const tourBoot = cause == Kvasir::PM::ResetCause::watchdogTimer
                       && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    if(tourBoot) { (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000); }

    auto const previous = tourBoot ? static_cast<Step>(tour.step) : Step::start;
    switch(previous) {
    case Step::start:
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
        tour.magic = Tour::magicValue;
        tour.ok    = 0;
        tour.fail  = 0;
        break;
    case Step::cannot:
        {
            auto const tookMs = starvation ? starvation->uptimeMs - tour.wedgedAtMs : 0xFFFF'FFFFU;
            // the window, one period to request, the loop's next turn, one period to escalate: no recovery window
            constexpr std::uint32_t boundMs = 200 + 20 + 3 * 10 + 20;
            UC_LOG_I("DEFER|RECORD|cannot|escalated {} ms after the wedge (bound {} ms)|rungs {}",
                     tookMs,
                     boundMs,
                     recoveries ? recoveries->escalatedAttempts : 0U);
            judge(starvedCheckIs(starvation, "engine") && recoveries && recoveries->total == 1
                    && recoveries->escalatedAttempts == 1 && recoveries->inProgress == 0
                    && tookMs <= boundMs,
                  "1|engine: Recovery::cannot escalated at the next service(), after 1 rung");
            break;
        }
    case Step::hang:
        judge(starvedCheckIs(starvation, "loop") && recoveries && recoveries->inProgress == 0,
              "2|main loop hung: the interrupt named 'loop' in the starvation record");
        break;
    case Step::hangInRecovery:
        judge(starvedCheckIs(starvation, "loop") && recoveries && recoveries->inProgress != 0
                && Kvasir::Health::inProgressCheck(recoveries->inProgress) == indexOf("engine")
                && Kvasir::Health::inProgressAttempt(recoveries->inProgress) == 1,
              "3|hang inside onStarved: 'loop' starved, KHRV names engine's rung 1");
        break;
    case Step::done: break;
    }

    // a healthy second first; the supervisor's first turn (in the interrupt) arms the watchdog
    TickAlarm::arm(Clock::now() + 10ms);
    runFor(1s);
    judge(Health::worstMs(indexOf("engine")) < 200 && Health::worstMs(indexOf("loop")) < 100,
          "healthy second: every check within its window");

    auto const engine = indexOf("engine");
    switch(previous) {
    case Step::start:
        {
            UC_LOG_I("DEFER|STEP|0|wedging engine once");
            Sim::engineWedged = 1;
            bool const back   = runUntil(2s, [&] { return Health::recoveredCount(engine) == 1; });
            judge(back && Health::attemptOf(engine) == 0 && Sim::onStarvedCalls == 1,
                  "0|engine wedged once: rung 1 requested, run by the loop, recovered");
            judge(Sim::ipsrInOnStarved == 0, "0|onStarved ran in thread mode (IPSR 0)");
            judge(Sim::pendingSeen == 1, "0|the request was pending until the loop's next turn");
            UC_LOG_I("DEFER|STEP|0|engine wedged for good, its onStarved cannot");
            tour.step         = static_cast<std::uint32_t>(Step::cannot);
            tour.expect       = Tour::expectValue;
            Sim::engineCannot = 1;
            tour.wedgedAtMs   = uptimeMs();
            Sim::engineWedged = 1;
            break;
        }
    case Step::cannot:
        UC_LOG_I("DEFER|STEP|1|hanging the main loop");
        tour.step   = static_cast<std::uint32_t>(Step::hang);
        tour.expect = Tour::expectValue;
        // no announce here: the supervisor's StopFeeding announces the reset from the interrupt
        while(true) {}
    case Step::hang:
        UC_LOG_I("DEFER|STEP|2|onStarved of engine hangs");
        tour.step         = static_cast<std::uint32_t>(Step::hangInRecovery);
        tour.expect       = Tour::expectValue;
        Sim::engineHang   = 1;
        Sim::engineWedged = 1;
        break;
    case Step::hangInRecovery: UC_LOG_I("DEFER|DONE|ok={}|fail={}", tour.ok, tour.fail); idle();
    case Step::done:           idle();
    }
    // the supervisor escalates from the interrupt: the next boot judges
    runFor(5s);
    judge(false, "the watchdog did not bite");
    UC_LOG_I("DEFER|DONE|ok={}|fail={}", tour.ok, tour.fail);
    idle();
}

template struct Kvasir::Startup::Start<Startup>;
