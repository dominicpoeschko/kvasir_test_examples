// 170_link_health: a health check fed from a part's link (kvasir/Health/LinkCheck.hpp) - the seam between a driver's own
// recovery (rung 1-2: probing, its retry) and the health supervisor (rung 4-5: onStarved, the policy, the watchdog).
// Simulated parts whose link() a script steers, each listed with a LinkCheck (or a PolledCheck) instead of check-in
// lines in main - and one local of main, fed by one checkInIf line in the loop. A tour across one watchdog reset:
// healthy, an offline part, a part that is restarted by its check's onStarved and comes back, the local part offline
// with offline beats switched off (its onStarved asks the loop to restart it), a predicate check, then a part absent
// for good - the supervisor starves it and the watchdog resets; the next boot names it and goes on healthy. Judges
// itself: LINK|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Health::LinkCheck<Part, C>: a Startup entry (its turn() on Hook::MainLoop + Check<C>) that checks in
//     while Part::link() is answering or offline; starting and absent do not beat
//   - offline beats (not talked to on purpose: a bridged-off part does not reset the board); `offlineBeats = false`
//     in the check Config opts out
//   - the part's recovery through the Config's own onStarved (LinkCheck adds none): restarted on rung 1, the part
//     answers within the recovery window, "back after recovery 1", no reset
//   - LinkCheck<Health::Of<object>, C>: an object of static storage duration with a link() member
//   - Health::checkInIf<C>(x.link()) for a local of main (no static storage, so no entry can name it): one call in the
//     loop, Check<C> in an entry's Extends; `offlineBeats = false` in its Config, and its onStarved only sets a request
//     the owning loop serves (the contract: never wait, start the recovery)
//   - Health::PolledCheck<&predicate, C>: a product predicate ("every store written") as a check
//   - a part absent for good: starved by name, the StopFeeding policy, the watchdog, the record at the next boot
#include "Board.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Health/LinkCheck.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;
using Kvasir::Link;

using Clock = HW::TimerClock;

constexpr auto window = 200ms;   // every check's maxInterval

namespace Sim {
// the parts' links, steered by the tour (a real driver derives its link from its own state)
inline Link volatile radio    = Link::answering;
inline Link volatile sensor   = Link::answering;
inline bool volatile stored   = true;   // the predicate's answer
inline std::uint32_t restarts = 0;      // the radio's onStarved calls
}   // namespace Sim

// a static part: the radio, restarted by its check's onStarved
struct Radio {
    static Link link() { return Sim::radio; }
};

// an object part: the sensor
struct Sensor {
    [[nodiscard]] Link link() const { return Sim::sensor; }
};

inline Sensor sensor{};

// a part main owns: the bridge, a local of main (a real one would be a driver object on main's stack)
struct Bridge {
    Link state = Link::answering;

    [[nodiscard]] Link link() const { return state; }
};

namespace Sim {
inline bool volatile bridgeRestartAsked
  = false;   // set by the bridge check's onStarved, served by main's loop
inline std::uint32_t bridgeRestarts = 0;
}   // namespace Sim

struct RadioCheck {
    static constexpr std::string_view name           = "radio";
    static constexpr auto             maxInterval    = window;
    static constexpr auto             recoveryWindow = window;

    // rung 1: start the part's restart and return (the contract: never wait for it); the simulated restart works
    static void onStarved() {
        ++Sim::restarts;
        Sim::radio = Link::answering;
    }
};

struct SensorCheck {
    static constexpr std::string_view name        = "sensor";
    static constexpr auto             maxInterval = window;
};

struct StoreCheck {
    static constexpr std::string_view name        = "store";
    static constexpr auto             maxInterval = window;
};

struct BridgeCheck {
    static constexpr std::string_view name           = "bridge";
    static constexpr auto             maxInterval    = window;
    static constexpr auto             recoveryWindow = window;
    static constexpr bool offlineBeats = false;   // switched off is no excuse for this part

    // rung 1: ask the bridge's owner for a restart; the part is main's local, so the loop serves the request
    static void onStarved() { Sim::bridgeRestartAsked = true; }
};

// Check<C> is no Startup entry itself: an entry's Extends lists it (LinkCheck's does, next to its turn())
struct BridgeHealth {
    using Extends = brigand::list<Kvasir::Health::Check<BridgeCheck>>;
};

inline bool allStored() { return Sim::stored; }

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
                             Kvasir::Health::LinkCheck<Radio, RadioCheck>,
                             Kvasir::Health::LinkCheck<Kvasir::Health::Of<sensor>, SensorCheck>,
                             Kvasir::Health::PolledCheck<&allStored, StoreCheck>,
                             BridgeHealth,     // the bridge's check, fed by checkInIf in the loop
                             KeepStarvation,   // before Service<>: the record before its report
                             Kvasir::Health::Service<>>;   // last: after the checks it judges

struct HealthConfig {
    static constexpr auto period = 10ms;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

template<>
struct Kvasir::Health::SupervisorFor<Kvasir::Tag::User> {
    using type = ::Health;
};

namespace {
struct Tour {
    static constexpr std::uint32_t magicValue  = 0x7E57'11CBU;
    static constexpr std::uint32_t expectValue = 0xE7EC'71CBU;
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
    UC_LOG_I("LINK|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// the loop: the local part's check-in line, every entry's turn (the parts' checks, then the supervisor), the bridge's
// restart when its check asked for one, a toggling LED as its side effect
void loopFor(Bridge&         bridge,
             Clock::duration d) {
    auto const until = Clock::now() + d;
    auto       blink = Clock::now();
    while(Clock::now() < until) {
        Kvasir::Health::checkInIf<BridgeCheck>(bridge.link());
        Startup::run<Kvasir::Hook::MainLoop>();
        if(Sim::bridgeRestartAsked) {
            Sim::bridgeRestartAsked = false;
            ++Sim::bridgeRestarts;
            bridge.state = Link::answering;   // the simulated restart works
        }
        if(Clock::now() - blink > 100ms) {
            blink = Clock::now();
            apply(toggle(HW::Pin::led{}));
        }
    }
}

// the checks' indexes, in list order
constexpr std::size_t radioIx = 0, sensorIx = 1, storeIx = 2, bridgeIx = 3, checks = 4;

bool allWithin() {
    return Health::worstMs(radioIx) < window.count() && Health::worstMs(sensorIx) < window.count()
        && Health::worstMs(storeIx) < window.count() && Health::worstMs(bridgeIx) < window.count();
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
    Bridge bridge{};

    if(!tourBoot) {
        tour.magic = Tour::magicValue;
        tour.ok    = 0;
        tour.fail  = 0;
        UC_LOG_I(
          "LINK|STEP|every part answering: three checks fed from their links, one checkInIf line "
          "in main");
        loopFor(bridge, 1s);
        judge(allWithin(), "healthy: every check within its window");

        UC_LOG_I("LINK|STEP|the sensor offline for 3 x maxInterval: offline beats");
        Sim::sensor = Link::offline;
        loopFor(bridge, 3 * window);
        Sim::sensor = Link::answering;
        loopFor(bridge, 100ms);
        judge(Health::worstMs(sensorIx) < window.count(),
              "offline is a beat: the sensor's check never starved");

        UC_LOG_I(
          "LINK|STEP|the radio absent: its check's onStarved restarts it, it answers within the "
          "window");
        Sim::radio = Link::absent;
        loopFor(bridge, 3 * window);
        judge(Sim::restarts == 1 && Sim::radio == Link::answering,
              "one restart from onStarved (rung 1)");
        judge(!Kvasir::Health::starvationRecorded(),
              "no starvation: the supervisor fed on through the recovery");
        auto const rec = Kvasir::Health::lastRecovery.load();
        judge(rec && rec->total >= 1 && rec->lastCheck == radioIx,
              "the recovery record: the radio, back after it");

        UC_LOG_I(
          "LINK|STEP|the bridge (a local of main) offline: no beat for it, its onStarved asks the "
          "loop for a "
          "restart");
        bridge.state = Link::offline;
        loopFor(bridge, 3 * window);
        judge(Sim::bridgeRestarts == 1 && bridge.link() == Link::answering,
              "checkInIf: offline is no beat with offlineBeats = false; one restart, asked by "
              "onStarved, run by the "
              "loop");
        judge(!Kvasir::Health::starvationRecorded(),
              "no starvation: the bridge answered within its recovery window");
        auto const rec2 = Kvasir::Health::lastRecovery.load();
        judge(rec2 && rec2->total >= 2 && rec2->lastCheck == bridgeIx,
              "the recovery record: the bridge, back after it");

        UC_LOG_I("LINK|STEP|the predicate false for half a window, then true again: not starved");
        Sim::stored = false;
        loopFor(bridge, window / 2);
        Sim::stored = true;
        loopFor(bridge, window);
        judge(Health::worstMs(storeIx) < window.count(),
              "a predicate check: false briefly is not a starvation");

        UC_LOG_I("LINK|STEP|the sensor absent for good: starved by name, the watchdog resets");
        tour.expect = Tour::expectValue;
        Sim::sensor = Link::absent;
        loopFor(bridge, 3s);
        judge(false, "the watchdog did not bite");
        UC_LOG_I("LINK|DONE|ok={}|fail={}", tour.ok, tour.fail);
    } else {
        if(last) {
            UC_LOG_I("LINK|RECORD|check #{} '{}'|silent {} ms|allowed {} ms",
                     last->check,
                     last->check < checks ? Health::name(last->check) : std::string_view{"?"},
                     last->silentMs,
                     last->allowedMs);
        }
        judge(last && last->check == sensorIx && Health::name(last->check) == "sensor",
              "the absent sensor: named by the record after the reset");
        loopFor(bridge, 1s);
        judge(allWithin(), "healthy again after the reset, by itself");
        UC_LOG_I("LINK|DONE|ok={}|fail={}", tour.ok, tour.fail);
    }
    while(true) { loopFor(bridge, 1s); }
}

template struct Kvasir::Startup::Start<Startup>;
