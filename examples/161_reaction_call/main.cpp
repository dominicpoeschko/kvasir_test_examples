// 161_reaction_call: the Call<&fn> reactions, each through its component's late hook (the table in
// kvasir/Port/Hooks.hpp). Boot 1: a register wait that times out calls the application with the register's address,
// a failed soft check calls it after its line, and a health check that stops checking in calls it with what starved
// - then the watchdog resets the chip. Boot 2: the boot guard (limit 1) counts that starved run as a failure and, at
// its limit, calls the application from its runtimeInit, before main. A tour across that one reset, judged on the
// board: CALL|DONE|ok=..|fail=..
//
// What it shows
//   - Register::WaitPolicy = OnTimeout::Call<&onTimeout>: every wait that names no policy is bounded, and a timeout
//     calls fn(address) and hands back the WaitResult (the boot holds SPI1 in reset: RESETS.RESET_DONE.spi1 never
//     sets); the chip's own boot waits ran under it too, without a timeout
//   - Check::SoftFailureReaction = OnSoftFailure::Call<&onSoftFailure>: KVASIR_SOFT_CHECK's error line, then fn, then
//     false - also in the sanitize variant, whose default would panic
//   - Health::StarvationReaction = OnStarvation::Call<&onStarved>: fn gets the Starved (name, silence, allowed), notes
//     it in .noInit and announces the coming reset; KeepFeeding is false, so the watchdog resets the chip
//   - BootGuard::LimitReaction = OnLimit::Call<&onLimit>: fn gets the guard's Report at the limit (verdict failure,
//     the last failure a starvation; a record an earlier image left may make it two failed runs)
#include <cstdint>
#include <kvasir/Register/Wait.hpp>
#include <kvasir/StartUp/StartUp.hpp>

namespace { void onTimeout(std::uint32_t address); }   // namespace

// before anything instantiates a chip wait (101_bounded_wait's rule)
template<>
struct Kvasir::Register::WaitPolicy<Kvasir::Tag::User> {
    using type = Kvasir::Register::OnTimeout::Call<&onTimeout>;
};

#include "Board.hpp"

#include <chrono>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootGuard.hpp>
#include <kvasir/Runtime/Check.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
// what the tour keeps across the watchdog's reset
struct Tour {
    static constexpr std::uint32_t magicValue  = 0xCA11'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7EDCU;
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  ok;
    std::uint32_t                  fail;
    std::uint32_t                  starvedCalls;   // onStarved in boot 1
    std::uint32_t                  starvedSilentMs;
    std::uint32_t limitCalls;   // onLimit, from the guard's runtimeInit (before main)
    std::uint32_t limitConsecutive;
    std::uint32_t limitLastFailure;
    std::uint32_t limitVerdict;
};

[[gnu::section(".noInit")]] Tour volatile tour;

std::uint32_t volatile timeoutCalls   = 0;
std::uint32_t volatile timeoutAddress = 0;
std::uint32_t volatile softCalls      = 0;

void onTimeout(std::uint32_t address) {
    timeoutCalls   = timeoutCalls + 1;
    timeoutAddress = address;
}

void onSoftFailure() { softCalls = softCalls + 1; }

void onStarved(Kvasir::Health::Starved const& s) {
    tour.starvedCalls    = tour.starvedCalls + 1;
    tour.starvedSilentMs = s.silentMs;
    UC_LOG_I("CALL|STARVED|'{}'|silent {} ms|allowed {} ms", s.name, s.silentMs, s.allowedMs);
    // the watchdog resets the chip next: the printer stays off it meanwhile (StopFeeding does the same)
    (void)Kvasir::AnnouncedReset::announce(std::chrono::milliseconds{s.timeoutMs} + 1s);
}

void onLimit(Kvasir::BootGuard::Report const& r) {
    tour.limitCalls       = tour.limitCalls + 1;
    tour.limitConsecutive = r.state.consecutive;
    tour.limitLastFailure = r.state.lastFailure;
    tour.limitVerdict     = static_cast<std::uint32_t>(r.verdict);
}

// whether main checks in this turn
bool volatile beating = true;
}   // namespace

template<>
struct Kvasir::Check::SoftFailureReaction<Kvasir::Tag::User> {
    using type = Kvasir::Check::OnSoftFailure::Call<&onSoftFailure>;
};

template<>
struct Kvasir::Health::StarvationReaction<Kvasir::Tag::User> {
    using type = Kvasir::Health::OnStarvation::Call<&onStarved>;
};

template<>
struct Kvasir::BootGuard::LimitReaction<Kvasir::Tag::User> {
    using type = Kvasir::BootGuard::OnLimit::Call<&onLimit>;
};

struct GuardConfig {
    static constexpr std::uint16_t limit        = 1;
    static constexpr auto          healthyAfter = 30s;   // boot 1 starves well before: a failed run
};

using Guard = Kvasir::BootGuard::Guard<GuardConfig, Clock>;

struct LoopHealth {
    static constexpr std::string_view name        = "loop";
    static constexpr auto             maxInterval = 100ms;
};

struct Loop {
    static void turn() {
        if(beating) { Kvasir::Health::checkIn<LoopHealth>(); }
    }

    using Extends = brigand::list<Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &turn>,
                                  Kvasir::Health::Check<LoopHealth>>;
};

struct WatchdogConfig {
    static constexpr auto clockSpeed   = HW::crystalSpeed;
    static constexpr auto overrunTime  = std::chrono::milliseconds{500};
    static constexpr bool pauseOnDebug = false;   // the printer reads over SWD all the time
    static constexpr bool gatedFeed    = true;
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
                                         Loop>;

struct HealthConfig {
    static constexpr auto period = 10ms;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

namespace {
using Resets = Kvasir::Peripheral::RESETS::Registers<>;

// RESETS.RESET_DONE's address: what onTimeout gets
constexpr std::uint32_t resetDoneAddress = Kvasir::Register::RegisterTraits<
  std::remove_cvref_t<decltype(Resets::RESET_DONE::spi1)>>::address;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("CALL|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

void runFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {
        Startup::run<Kvasir::Hook::MainLoop>();
        Health::service();
    }
}

std::uint32_t volatile depth = 9;
}   // namespace

int main() {
    Health::
      holdOff();   // a watchdog reset leaves the watchdog armed: the supervisor's first turn arms it again
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    bool const tourBoot = cause == Kvasir::PM::ResetCause::watchdogTimer
                       && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    // a printer that heard the announced reset reconnects after it (98_health_watchdog's rule)
    (void)Kvasir::AnnouncedReset::waitForPrinter(3s);

    if(tourBoot) {
        // boot 2: the guard judged the starved run before main and called onLimit
        UC_LOG_I(
          "CALL|LIMIT|calls={}|verdict={}|consecutive={}|last failure={}",
          tour.limitCalls,
          Kvasir::BootGuard::name(static_cast<Kvasir::BootGuard::Verdict>(tour.limitVerdict)),
          tour.limitConsecutive,
          Kvasir::BootGuard::name(static_cast<Kvasir::BootGuard::Failure>(tour.limitLastFailure)));
        judge(tour.starvedCalls == 1U && tour.starvedSilentMs > 100U
                && tour.starvedSilentMs <= 120U,
              "boot 1's starved check: onStarved called once, silent just over 100 ms");
        judge(tour.limitCalls == 1U && tour.limitConsecutive >= 1U
                && tour.limitVerdict
                     == static_cast<std::uint32_t>(Kvasir::BootGuard::Verdict::failure)
                && tour.limitLastFailure
                     == static_cast<std::uint32_t>(Kvasir::BootGuard::Failure::starvation),
              "the guard at its limit: onLimit called once with a starvation failure");
        Health::holdOff();
        while(true) {
            UC_LOG_I("CALL|DONE|ok={}|fail={}", tour.ok, tour.fail);
            runFor(2s);
            StackProtector::turn();
        }
    }

    // boot 1
    tour.magic        = Tour::magicValue;
    tour.ok           = 0;
    tour.fail         = 0;
    tour.starvedCalls = 0;
    tour.limitCalls   = 0;

    // 1. a wait that times out: onTimeout with the register's address, the WaitResult back
    {
        using namespace Kvasir::Register;
        auto const before = timeoutCalls;
        auto const w      = waitUntil<Bound::Polls<1'000>>(isSet(Resets::RESET_DONE::spi1));
        judge(w.timedOut && w.polls == 1'000 && timeoutCalls == before + 1U
                && timeoutAddress == resetDoneAddress,
              "a wait that times out: onTimeout(RESET_DONE), carries on");
        auto const fine = waitUntil<Bound::Polls<10>>(isSet(Resets::RESET_DONE::io_bank0));
        judge(fine && fine.polls == 1 && timeoutCalls == before + 1U, "a wait that holds: no call");
    }

    // 2. a failed soft check: its line, onSoftFailure, false
    bool const soft = KVASIR_SOFT_CHECK(depth < 8U, "depth {} over 8", depth);
    judge(!soft && softCalls == 1U && KVASIR_SOFT_CHECK(depth < 16U) && softCalls == 1U,
          "a failed soft check: onSoftFailure once, false, the run goes on");

    // 3. a healthy second, then the check falls silent: onStarved, the watchdog resets the chip
    runFor(1s);
    UC_LOG_I("CALL|STEP|silencing the loop's check");
    tour.expect = Tour::expectValue;
    beating     = false;
    runFor(3s);
    judge(false, "the watchdog did not bite");
    UC_LOG_I("CALL|DONE|ok={}|fail={}", tour.ok, tour.fail);
    while(true) {
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
