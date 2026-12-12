// 126_health_recovery: a health check's own recovery before the supervisor's policy (Kvasir::Health, a check
// Config's onStarved). A simulated engine whose "bus" can wedge, a core 1 that can hang, an LED blink that can
// stop, and a check with no recovery at all. A tour across boots: each boot wedges something and the next boot
// judges what the records and the boot guard say. Judges itself: RECOVERY|DONE|ok=..|fail=..
//
// What it shows
//   - onStarved on the check Config, next to name and maxInterval, in two forms: `Recovery onStarved(Attempt)`
//     (engine, core1: a ladder of recoveryAttempts rungs, each with recoveryWindow to beat again) and a plain
//     `void onStarved()` (led: one rung, window = maxInterval); `tick` has none and escalates directly
//   - the ladder: a beat inside the recovery window ends it ("back after recovery"), a beat starts it over, a check
//     still silent after the last rung goes to the unchanged policy (StopFeeding: log, record, announce, watchdog)
//   - the watchdog fed through the recovery windows (the engine's ladder outlasts the 500 ms timeout) and gated
//     all the time: onStarved never holds the key
//   - the "KHRV" record and Supervisor::logReport() at the next boot: recoveries of the run, the rungs spent before
//     an escalation, a reset that happened inside onStarved (named with the check and the rung)
//   - recoveryBudget: an onStarved that takes 5 ms is a warning and a count (recoveryOverruns()), not a failure
//   - a core 1 check recovered from core 0: rung 1 a request word core 1's loop would serve, rung 2 the PSM reset of
//     core 1 and a relaunch from core 0's main loop ("start a recovery, do not wait for it")
//   - Kvasir::BootGuard's `starvation` failure kind: a watchdog reset with a starvation record, or with a reset
//     inside onStarved, is "health check starved", the check's index as the detail
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootGuard.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <string_view>

using namespace std::chrono_literals;

// TIMER0: one counter for the chip, readable from both cores (HWConfigCommon.hpp, KVASIR_MULTICORE)
using Clock = HW::TimerClock;

namespace Sim {
// what is wedged; written by main, read by the loops and the recoveries
inline std::uint32_t volatile engineWedged    = 0;
inline std::uint32_t volatile enginePermanent = 0;   // onStarved cannot un-wedge it
inline std::uint32_t volatile engineSlow      = 0;   // onStarved takes 5 ms
inline std::uint32_t volatile engineHang      = 0;   // onStarved never returns
inline std::uint32_t volatile tickSilent      = 0;
inline std::uint32_t volatile ledStopped      = 0;
inline std::uint32_t volatile core1Wedge      = 0;   // core 1 spins with interrupts off
inline std::uint32_t volatile core1Request    = 0;   // rung 1 for core 1: a word its loop serves
inline std::uint32_t volatile relaunchCore1   = 0;   // rung 2: core 0's main loop relaunches core 1
}   // namespace Sim

namespace {
void busyWait(std::chrono::microseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {}
}
}   // namespace

struct EngineHealth {
    static constexpr std::string_view name             = "engine";
    static constexpr auto             maxInterval      = 200ms;
    static constexpr auto             recoveryAttempts = 2;
    static constexpr auto             recoveryWindow   = 300ms;

    static Kvasir::Health::Recovery onStarved(Kvasir::Health::Attempt a) {
        UC_LOG_I("RECOVERY|CALL|engine|attempt {} of {}", a.n + 1U, a.of);
        if(Sim::engineHang != 0) {
            // a reset nobody announces otherwise: the printer stays off the chip through it (RP2040 Rescue-DP park)
            (void)Kvasir::AnnouncedReset::announce(1'500);
            while(true) {}
        }
        if(Sim::engineSlow != 0) { busyWait(5ms); }
        if(Sim::enginePermanent == 0) { Sim::engineWedged = 0; }   // the "bus reset"
        return Kvasir::Health::Recovery::started;
    }
};

struct TickHealth {   // no onStarved: escalates at once
    static constexpr std::string_view name        = "tick";
    static constexpr auto             maxInterval = 50ms;
};

struct LedHealth {   // the plain form: one rung, window = maxInterval
    static constexpr std::string_view name        = "led";
    static constexpr auto             maxInterval = 300ms;

    static void onStarved() {
        UC_LOG_I("RECOVERY|CALL|led");
        apply(clear(HW::Pin::led{}));
        Sim::ledStopped = 0;
    }
};

struct Core1Health {
    static constexpr std::string_view name             = "core1";
    static constexpr auto             maxInterval      = 100ms;
    static constexpr auto             recoveryAttempts = 2;
    static constexpr auto             recoveryWindow   = 200ms;

    static Kvasir::Health::Recovery onStarved(Kvasir::Health::Attempt a);
};

// the simulated engine and the other main-loop work, each checking in where it makes progress
struct Work {
    static inline HW::Every<Clock> engineEvery{20ms, Clock::time_point{}};
    static inline HW::Every<Clock> tickEvery{10ms, Clock::time_point{}};
    static inline HW::Every<Clock> blinkEvery{100ms, Clock::time_point{}};

    static void turn() {
        if(engineEvery.due() && Sim::engineWedged == 0) { Kvasir::Health::checkIn<EngineHealth>(); }
        if(tickEvery.due() && Sim::tickSilent == 0) { Kvasir::Health::checkIn<TickHealth>(); }
        if(blinkEvery.due() && Sim::ledStopped == 0) {
            apply(toggle(HW::Pin::led{}));
            Kvasir::Health::checkIn<LedHealth>();
        }
    }

    using Extends = brigand::list<Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &turn>,
                                  Kvasir::Health::Check<EngineHealth>,
                                  Kvasir::Health::Check<TickHealth>,
                                  Kvasir::Health::Check<LedHealth>,
                                  // core 1 checks in; the check is judged on core 0
                                  Kvasir::Health::Check<Core1Health>>;
};

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main();

constexpr auto launchTimeoutMs = 100;

using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, launchTimeoutMs>,
                                             Core1FaultHandler>;

// rung 1: a request core 1's loop serves - no help when it spins with interrupts off; rung 2: stop core 1 through
// the PSM now, relaunch it from the main loop (launch() waits for the handshake: not in here)
Kvasir::Health::Recovery Core1Health::onStarved(Kvasir::Health::Attempt a) {
    UC_LOG_I("RECOVERY|CALL|core1|attempt {} of {}", a.n + 1U, a.of);
    if(a.n == 0) {
        Sim::core1Request = 1;
    } else {
        Sim::core1Wedge = 0;
        Core1::reset();
        Sim::relaunchCore1 = 1;
    }
    return Kvasir::Health::Recovery::started;
}

[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main() {
    HW::Every<Clock> beat{10ms, Clock::now()};
    while(true) {
        if(Sim::core1Wedge != 0) {
            asm volatile("cpsid i" ::: "memory");
            while(true) {}
        }
        if(Sim::core1Request != 0) {
            Sim::core1Request = 0;
        }   // "restart my engine": nothing to do here
        if(beat.due()) { Kvasir::Health::checkIn<Core1Health>(); }
    }
}

struct GuardConfig {
    static constexpr std::uint16_t limit = 20;   // only the verdict is wanted here, not the policy
};

using Guard = Kvasir::BootGuard::Guard<GuardConfig, Clock>;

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
                                         Clock,
                                         HW::ComBackend,
                                         Guard,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Work,
                                         Core1>;

struct HealthConfig {
    static constexpr auto period = 10ms;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

static_assert(Health::worstToEscalationMs<EngineHealth>() == 200 + 2 * 300 + 3 * 10 + 500);

namespace {
enum class Step : std::uint32_t { start, engine, tick, hang, done };

struct Tour {
    static constexpr std::uint32_t magicValue  = 0x7EC0'7E12U;
    static constexpr std::uint32_t expectValue = 0x7EC0'E5C7U;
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
    UC_LOG_I("RECOVERY|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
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

void turn() {
    Startup::run<Kvasir::Hook::MainLoop>();
    Health::service();
    if(Sim::relaunchCore1 != 0) {
        Sim::relaunchCore1 = 0;
        UC_LOG_I("RECOVERY|CORE1|relaunched: {}", Core1::launch());
    }
}

void runFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) { turn(); }
}

// run until `done` or `d`; true if done
template<typename F>
bool runUntil(std::chrono::milliseconds d,
              F&&                       done) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {
        turn();
        if(done()) { return true; }
    }
    return false;
}

bool guardSays(std::string_view check) {
    auto const& r = Guard::report();
    return r.verdict == Kvasir::BootGuard::Verdict::failure
        && r.state.lastFailure == static_cast<std::uint8_t>(Kvasir::BootGuard::Failure::starvation)
        && r.state.lastDetail == indexOf(check);
}

[[noreturn]] void idle() {
    while(true) {
        turn();
        StackProtector::turn();
    }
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
    case Step::engine:
        {
            bool const named  = starvation && starvation->check < Health::n
                             && Health::name(starvation->check) == "engine";
            auto const tookMs = starvation ? starvation->uptimeMs - tour.wedgedAtMs : 0xFFFF'FFFFU;
            // from the wedge to the escalation: the window, both rungs, a period each, plus the last beat's 20 ms
            auto const boundMs
              = Health::worstToEscalationMs<EngineHealth>() - Health::timeoutMs + 20 + 10;
            UC_LOG_I(
              "RECOVERY|RECORD|engine|escalated {} ms after the wedge (bound {} ms)|recovered "
              "{}|rungs {}",
              tookMs,
              boundMs,
              recoveries ? recoveries->total : 0U,
              recoveries ? recoveries->escalatedAttempts : 0U);
            judge(named && recoveries && recoveries->total == 1
                    && recoveries->escalatedAttempts == 2 && recoveries->inProgress == 0
                    && tookMs > 200 + 2 * 300 && tookMs <= boundMs,
                  "0|engine recovered once, then escalated after 2 attempts, within the bound");
            judge(guardSays("engine"), "0|boot guard: health check starved, detail 'engine'");
            break;
        }
    case Step::tick:
        judge(starvation && starvation->check < Health::n
                && Health::name(starvation->check) == "tick" && recoveries
                && recoveries->escalatedAttempts == 0 && recoveries->total == 0,
              "1|tick (no onStarved) escalated directly");
        judge(guardSays("tick"), "1|boot guard: health check starved, detail 'tick'");
        break;
    case Step::hang:
        judge(!starvation && recoveries && recoveries->inProgress != 0
                && Kvasir::Health::inProgressCheck(recoveries->inProgress) == indexOf("engine")
                && Kvasir::Health::inProgressAttempt(recoveries->inProgress) == 1,
              "4|reset inside onStarved of engine (attempt 1) named, no starvation record");
        judge(guardSays("engine"), "4|boot guard: a reset inside onStarved counts as a starvation");
        break;
    case Step::done: break;
    }

    // a healthy second first; the supervisor's first turn arms the watchdog
    runFor(1s);
    judge(Health::worstMs(indexOf("engine")) < 200 && Health::worstMs(indexOf("core1")) < 100,
          "healthy second: every check within its window");

    auto const engine = indexOf("engine");
    switch(previous) {
    case Step::start:
        {
            UC_LOG_I("RECOVERY|STEP|0|wedging engine once");
            Sim::engineWedged = 1;
            bool const back   = runUntil(2s, [&] { return Health::recoveredCount(engine) == 1; });
            judge(back && Health::attemptOf(engine) == 0,
                  "0|engine wedged once: recovered by rung 1");
            runFor(1s);
            judge(Health::attemptOf(engine) == 0 && Health::recoveredCount(engine) == 1,
                  "0|a healthy second after it: the ladder starts over");
            UC_LOG_I("RECOVERY|STEP|0|wedging engine for good");
            tour.step            = static_cast<std::uint32_t>(Step::engine);
            tour.expect          = Tour::expectValue;
            Sim::enginePermanent = 1;
            tour.wedgedAtMs      = uptimeMs();
            Sim::engineWedged    = 1;
            break;
        }
    case Step::engine:
        UC_LOG_I("RECOVERY|STEP|1|silencing tick (no onStarved)");
        tour.step       = static_cast<std::uint32_t>(Step::tick);
        tour.expect     = Tour::expectValue;
        Sim::tickSilent = 1;
        break;
    case Step::tick:
        {
            auto const core1 = indexOf("core1");
            UC_LOG_I("RECOVERY|STEP|2|wedging core 1 (interrupts off)");
            Sim::core1Wedge  = 1;
            bool const back1 = runUntil(3s, [&] { return Health::recoveredCount(core1) == 1; });
            judge(back1 && Core1::running(),
                  "2|core 1 recovered by its reset and relaunch, no chip reset");

            UC_LOG_I("RECOVERY|STEP|3|engine's recovery takes 5 ms (budget 2 ms)");
            Sim::engineSlow   = 1;
            Sim::engineWedged = 1;
            bool const back3  = runUntil(2s, [&] { return Health::recoveredCount(engine) == 1; });
            Sim::engineSlow   = 0;
            judge(back3 && Health::recoveryOverruns() == 1, "3|overrun counted, recovered");

            UC_LOG_I("RECOVERY|STEP|led|stopping the blink (plain onStarved)");
            auto const led   = indexOf("led");
            Sim::ledStopped  = 1;
            bool const backL = runUntil(2s, [&] { return Health::recoveredCount(led) == 1; });
            judge(backL, "led|the plain void onStarved() recovered it");

            UC_LOG_I("RECOVERY|STEP|4|onStarved of engine hangs");
            tour.step         = static_cast<std::uint32_t>(Step::hang);
            tour.expect       = Tour::expectValue;
            Sim::engineHang   = 1;
            Sim::engineWedged = 1;
            break;
        }
    case Step::hang: UC_LOG_I("RECOVERY|DONE|ok={}|fail={}", tour.ok, tour.fail); idle();
    case Step::done: idle();
    }
    // the supervisor escalates (or the watchdog bites inside onStarved): the next boot judges
    runFor(5s);
    judge(false, "the watchdog did not bite");
    UC_LOG_I("RECOVERY|DONE|ok={}|fail={}", tour.ok, tour.fail);
    idle();
}

template struct Kvasir::Startup::Start<Startup>;
