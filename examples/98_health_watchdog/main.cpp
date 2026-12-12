// 98_health_watchdog: a health-gated watchdog (Kvasir::Health, kvasir/Health/Health.hpp). Two checks - "blink" from
// a main-loop turn(), "tick" from a 10 ms TIMER alarm interrupt - and a supervisor that feeds the watchdog only
// while both check in. A tour across boots: each boot silences one check and the next boot names it from the
// starvation record; the last step hangs the main loop, which the watchdog catches with no record. Judges itself:
// HEALTH|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Health::Check<C> in an entry's Extends, Health::checkIn<C>() where the progress is (one store; from
//     an interrupt too)
//   - Kvasir::Health::Supervisor<Startup, Watchdog, Clock, Config>: the checks found in the Startup list at compile
//     time (Startup::ExtendsOn<Hook::HealthCheck>), service() each turn, the watchdog fed only while every check is
//     inside its window; AllChecksReported once
//   - the watchdog's gatedFeed: only the supervisor holds the key - a plain Watchdog::feed(), arm() or disarm()
//     does not compile. Health::holdOff() stops a watchdog the last run left armed, the supervisor's first
//     service() arms it: not the Startup list - nothing feeds it before that
//   - the default StopFeeding policy: the starved check named in the log and in a CRC-checked .noInit record,
//     the coming reset announced to the printer, then the watchdog bites; Supervisor::logReport() at the next boot
//   - the statistics: each check's longest silence (Supervisor::worstMs)
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
enum class Silence : std::uint32_t { none, blink, tick };

// what this boot silences, decided in main
std::uint32_t volatile silence = 0;

std::uint32_t volatile ticks = 0;
}   // namespace

struct BlinkHealth {
    static constexpr std::string_view name        = "blink";
    static constexpr auto             maxInterval = 300ms;
};

struct TickHealth {
    static constexpr std::string_view name        = "tick";
    static constexpr auto             maxInterval = 50ms;
};

namespace Alarms { void onTick(); }   // namespace Alarms

using TickAlarm = Kvasir::Timer::Alarm<HW::TimerClock, 0, &Alarms::onTick>;

// the blink: a main-loop turn, checking in each time it toggles
struct Blink {
    static inline HW::Every<Clock> every{100ms, Clock::time_point{}};

    static void turn() {
        if(every.due()) {
            apply(toggle(HW::Pin::led{}));
            if(silence != static_cast<std::uint32_t>(Silence::blink)) {
                Kvasir::Health::checkIn<BlinkHealth>();
            }
        }
    }

    using Extends = brigand::list<Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &turn>,
                                  Kvasir::Health::Check<BlinkHealth>,
                                  Kvasir::Health::Check<TickHealth>>;
};

namespace Alarms {
void onTick() {
    ticks = ticks + 1;
    if(silence != static_cast<std::uint32_t>(Silence::tick)) {
        Kvasir::Health::checkIn<TickHealth>();
    }
    TickAlarm::arm(HW::TimerClock::now() + 10ms);
}
}   // namespace Alarms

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
                                         HW::TimerClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         TickAlarm,
                                         Blink>;

struct HealthConfig {
    static constexpr auto period = 10ms;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

namespace {
enum class Step : std::uint32_t { start, blink, tick, hang, done };

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xEA17'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED4U;
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  step;   // what the previous boot did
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
    UC_LOG_I("HEALTH|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// run supervised for `d`, everything checking in except what `silence` says
void runFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {
        Startup::run<Kvasir::Hook::MainLoop>();
        Health::service();
    }
}
}   // namespace

int main() {
    // A watchdog reset leaves the RP2350's watchdog enabled (chip_rp2350 notes), and the boot below waits for a
    // printer: nothing may bite before the supervisor runs. Its first service() arms the watchdog.
    Health::holdOff();
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    auto const last = Health::takeLastStarvation();
    if(last) {
        UC_LOG_I("HEALTH|RECORD|check #{} '{}'|silent {} ms|allowed {} ms",
                 last->check,
                 last->check < 2 ? Health::name(last->check) : std::string_view{"?"},
                 last->silentMs,
                 last->allowedMs);
    }
    bool const tourBoot = cause == Kvasir::PM::ResetCause::watchdogTimer
                       && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    // a printer that heard the last announced reset reconnects after it: the next announcement must reach it, so
    // wait until it listens again (80_panic_reboot's rule; the watchdog is disarmed meanwhile)
    if(tourBoot) { (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000); }
    TickAlarm::arm(HW::TimerClock::now() + 10ms);

    auto const previous = tourBoot ? static_cast<Step>(tour.step) : Step::start;
    switch(previous) {
    case Step::start:
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
        tour.magic = Tour::magicValue;
        tour.ok    = 0;
        tour.fail  = 0;
        break;
    case Step::blink:
        judge(last && last->check < 2 && Health::name(last->check) == "blink"
                && last->silentMs > 300 && last->silentMs <= 300 + 2 * HealthConfig::period.count(),
              "silenced blink: named, silent just over 300 ms");
        break;
    case Step::tick:
        judge(last && last->check < 2 && Health::name(last->check) == "tick" && last->silentMs > 50
                && last->silentMs <= 50 + 2 * HealthConfig::period.count(),
              "silenced tick (an interrupt's check): named, silent just over 50 ms");
        break;
    case Step::hang:
        judge(!last, "main loop hung: the watchdog bit, no starvation record (nobody judged)");
        break;
    case Step::done: break;
    }

    // a second of healthy, supervised running first; the supervisor's first turn arms the watchdog
    runFor(1s);
    judge(Health::worstMs(0) < 300 && Health::worstMs(1) < 50,
          "healthy second: both checks within their windows");

    Step const next = previous == Step::start ? Step::blink
                    : previous == Step::blink ? Step::tick
                    : previous == Step::tick  ? Step::hang
                                              : Step::done;
    if(next == Step::done) {
        UC_LOG_I("HEALTH|DONE|ok={}|fail={}", tour.ok, tour.fail);
        while(true) {
            Startup::run<Kvasir::Hook::MainLoop>();
            Health::service();
            StackProtector::turn();
        }
    }
    UC_LOG_I("HEALTH|STEP|{}",
             std::string_view{next == Step::blink  ? "silencing blink"
                              : next == Step::tick ? "silencing tick"
                                                   : "hanging the main loop"});
    tour.step   = static_cast<std::uint32_t>(next);
    tour.expect = Tour::expectValue;
    if(next == Step::hang) {
        // a reset nobody announces otherwise: the printer stays off the chip through it (RP2040 Rescue-DP park)
        (void)Kvasir::AnnouncedReset::announce(1'500);
        while(true) {}   // no supervisor turn: the watchdog's 500 ms run out
    }
    silence = static_cast<std::uint32_t>(next == Step::blink ? Silence::blink : Silence::tick);
    // the supervisor starves the check, logs it, records it, announces the reset and stops feeding
    runFor(3s);
    judge(false, "the watchdog did not bite");
    UC_LOG_I("HEALTH|DONE|ok={}|fail={}", tour.ok, tour.fail);
    while(true) {
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
