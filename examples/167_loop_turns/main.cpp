// 167_loop_turns: the main-loop vocabulary (kvasir/Port/Extends.hpp) - every component's loop step is turn(), the
// health supervisor is a Startup entry (Kvasir::Health::Service<>), and a component the loop calls by hand is
// declared (Kvasir::Startup::DrivenByHand<...>). The loop sleeps (Kvasir::Executor): it wakes for the blink, the
// supervisor's next tick and the executor's own timers. A tour across one watchdog reset: a healthy sleeping run,
// then the blink falls silent and the supervisor - driven only from the hook - starves it; the next boot names it
// from the record and the run goes on healthy by itself. Judges itself: TURNS|DONE|ok=..|fail=..
//
// What it shows
//   - turn() returning Kvasir::Turn: Blink says when it next needs the loop (Turn::within), so the loop sleeps
//   - Kvasir::Health::Service<> in the list + the SupervisorFor<Tag::User> binding right after the supervisor's alias:
//     no hand service() in the loop, and the sleeping loop wakes for the supervisor's next tick (Supervisor::turn()
//     returns it)
//   - Kvasir::Startup::DrivenByHand<HandLed>: HandLed::turn() is called by hand; had HandLed an Extends on
//     Hook::MainLoop too, runTurn<Hook::MainLoop>() would not compile (README: the message)
//   - the starvation judged from the hook: the record, the reset, the next boot's report
#include "Board.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/Executor.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::TimerClock;

struct ExecConfig {
    using Clock = HW::TimerClock;
    using Wake  = Kvasir::Timer::Alarm<HW::TimerClock, 3, &Kvasir::noWork>;
};

constexpr auto blinkPeriod  = 100ms;
constexpr auto healthyFor   = 2s;
constexpr auto reportPeriod = 1s;

using Exec   = Kvasir::Executor<ExecConfig>;
using Report = Kvasir::ExecutorReport<Exec, reportPeriod>;

namespace {
// this boot silences the blink's check (decided in main)
bool volatile silenceBlink = false;

std::uint32_t volatile blinks   = 0;
std::uint32_t volatile ticks    = 0;
std::uint32_t volatile handRuns = 0;
}   // namespace

struct BlinkHealth {
    static constexpr std::string_view name        = "blink";
    static constexpr auto             maxInterval = 300ms;
};

struct TickHealth {
    static constexpr std::string_view name        = "tick";
    static constexpr auto             maxInterval = 50ms;
};

namespace Ticks { void onTick(); }   // namespace Ticks

using TickAlarm = Kvasir::Timer::Alarm<HW::TimerClock, 0, &Ticks::onTick>;

namespace Ticks {
// an interrupt's check: the alarm every 10 ms
void onTick() {
    ticks = ticks + 1;
    Kvasir::Health::checkIn<TickHealth>();
    TickAlarm::armIn(10ms);
}
}   // namespace Ticks

// the blink: a main-loop entry that says when it needs the loop next
struct Blink {
    static inline Kvasir::Every<Clock> every{blinkPeriod, Clock::time_point{}};

    static Kvasir::Turn turn() {
        auto const now = Clock::now();
        if(every.due(now)) {
            blinks = blinks + 1;
            apply(toggle(HW::Pin::led{}));
            if(!silenceBlink) { Kvasir::Health::checkIn<BlinkHealth>(); }
        }
        return Kvasir::Turn::within(every.next() - now);
    }

    using Extends = brigand::list<Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &Blink::turn>,
                                  Kvasir::Health::Check<BlinkHealth>,
                                  Kvasir::Health::Check<TickHealth>>;
};

// a component the loop drives by hand (no Extends): declared in the list with DrivenByHand
struct HandLed {
    static Kvasir::Turn turn() {
        handRuns = handRuns + 1;
        return Kvasir::Turn::idle();
    }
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

// The record of the run before's starvation, copied before Service<>'s runtimeInit reports (and takes) it - the
// runtimeInits run in list order, so this entry is listed before Service<>. The tour judges the copy.
struct KeepStarvation {
    static inline std::optional<Kvasir::Health::Starvation> last{};

    static void runtimeInit() { last = Kvasir::Health::lastStarvation.load(); }
};

using Startup
  = Kvasir::Startup::Startup<HW::ClockSettings,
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
                             Blink,
                             Kvasir::Startup::DrivenByHand<HandLed>,
                             KeepStarvation,   // before Service<>: the record before its report
                             Kvasir::Health::Service<>>;   // last: after the checks it judges

struct HealthConfig {
    static constexpr auto period = 10ms;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

// Service<>'s supervisor, right after the alias (a supervisor names its Startup, so the list names a tag)
template<>
struct Kvasir::Health::SupervisorFor<Kvasir::Tag::User> {
    using type = ::Health;
};

namespace {
struct Tour {
    static constexpr std::uint32_t magicValue  = 0x7E57'7A2BU;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED5U;
    std::uint32_t                  magic;
    std::uint32_t                  expect;   // set right before the reset this tour causes
    std::uint32_t                  ok;
    std::uint32_t                  fail;
};

[[gnu::section(".noInit")]] Tour volatile tour;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("TURNS|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// the loop: the hook (every entry's turn, the supervisor's last), the hand-driven component, then sleep until the
// earliest Turn
void loopFor(Clock::duration d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {
        Exec::sleep(Startup::runTurn<Kvasir::Hook::MainLoop>() | HandLed::turn());
    }
}

std::uint32_t sleptPermille() {
    auto const total = Report::total();
    return static_cast<std::uint32_t>(
      (std::chrono::duration_cast<std::chrono::microseconds>(total.slept).count() * 1000)
      / std::max<std::int64_t>(
        1,
        std::chrono::duration_cast<std::chrono::microseconds>(total.slept + total.awake).count()));
}
}   // namespace

int main() {
    // Before main: the boot line (version, reset cause, what the run before ended in) from Boot::Report, then
    // Service<>'s boot half - a watchdog reset leaves the RP2350's watchdog enabled, held off until the supervisor's
    // first turn arms it, and the line naming the check the run before starved
    HW::logBoardBanner();
    auto const cause    = Kvasir::PM::resetCause();
    auto const last     = KeepStarvation::last;
    bool const tourBoot = cause == Kvasir::PM::ResetCause::watchdogTimer
                       && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    // the printer reconnects after the announced reset: wait until it listens (98's rule)
    (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    Exec::adopt<Startup>();
    TickAlarm::armIn(10ms);

    if(!tourBoot) {
        tour.magic = Tour::magicValue;
        tour.ok    = 0;
        tour.fail  = 0;
        UC_LOG_I("TURNS|STEP|a healthy sleeping loop, the supervisor driven from the hook");
        loopFor(healthyFor);
        auto const slept = sleptPermille();
        UC_LOG_I(
          "TURNS|RUN|blinks {}|ticks {}|hand turns {}|slept {}.{}%|worst silence blink {} ms tick "
          "{} ms",
          blinks,
          ticks,
          handRuns,
          slept / 10,
          slept % 10,
          Health::worstMs(0),
          Health::worstMs(1));
        judge(Health::worstMs(0) < 300 && Health::worstMs(1) < 50,
              "healthy: both checks within their windows, judged by Service<> alone");
        judge(blinks + 1 >= healthyFor / blinkPeriod,
              "Blink's Turn::within woke the loop every 100 ms");
        judge(handRuns > 0, "the hand-driven component ran (declared, not listed with an Extends)");
        judge(slept > 500,
              "the loop sleeps most of the time: every entry says when it needs the loop");

        UC_LOG_I(
          "TURNS|STEP|silencing blink: the supervisor starves it from the hook, the watchdog "
          "resets");
        tour.expect  = Tour::expectValue;
        silenceBlink = true;
        loopFor(3s);
        judge(false, "the watchdog did not bite");
        UC_LOG_I("TURNS|DONE|ok={}|fail={}", tour.ok, tour.fail);
    } else {
        if(last) {
            UC_LOG_I("TURNS|RECORD|check #{} '{}'|silent {} ms|allowed {} ms",
                     last->check,
                     last->check < 2 ? Health::name(last->check) : std::string_view{"?"},
                     last->silentMs,
                     last->allowedMs);
        }
        judge(last && last->check < 2 && Health::name(last->check) == "blink"
                && last->silentMs > 300 && last->silentMs <= 300 + 2 * HealthConfig::period.count(),
              "the silenced blink: named by the record, silent just over 300 ms");
        loopFor(1s);
        judge(Health::worstMs(0) < 300 && Health::worstMs(1) < 50,
              "healthy again after the reset, by itself");
        UC_LOG_I("TURNS|DONE|ok={}|fail={}", tour.ok, tour.fail);
    }
    while(true) { Exec::sleep(Startup::runTurn<Kvasir::Hook::MainLoop>() | HandLed::turn()); }
}

template struct Kvasir::Startup::Start<Startup>;
