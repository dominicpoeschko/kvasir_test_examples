// 162_reaction_ignore: the Ignore reactions, the register wait's Log and the boot guard's Count, each through its
// component's late hook (the table in kvasir/Port/Hooks.hpp). Boot 1: two register waits time out under OnTimeout::Log
// (stored in the wait, one warning from TimeoutReport's main-loop turn), a starved health check, a failed soft check
// and a corrupt image check pass are ignored - the run goes on - then a KVASIR_PANIC ends the run (the default reaction
// records and reboots). Boot 2: the boot guard (limit 1) starts at its limit and OnLimit::Count counts it. Judged on
// the board: IGNORE|DONE|ok=..|fail=..
//
// What it shows
//   - Register::WaitPolicy = OnTimeout::Log: the wait only stores the register and counts (safe before logging
//     works, in an interrupt, in a RAM function); Register::TimeoutReport (kvasir/Register/WaitLog.hpp) in the
//     Startup list writes one warning per batch: "register wait: 2 timeout(s), the last on the register at 0x..."
//   - Health::StarvationReaction = OnStarvation::Ignore: no line of its own, the watchdog fed through a 450 ms silence
//     (500 ms watchdog), the starvation record still written
//   - Check::SoftFailureReaction = OnSoftFailure::Ignore: the soft check's own line, false, no panic (also sanitize)
//   - ImageCheck::MismatchReaction = OnMismatch::Ignore: a corrupt pass (KVASIR_IMAGE_CRC_TEST) and nothing else
//   - BootGuard::LimitReaction = OnLimit::Count: `limits` 0 in boot 1, 1 in boot 2 (the guard's own line in both)
#include <kvasir/Register/Wait.hpp>
#include <kvasir/StartUp/StartUp.hpp>

// before anything instantiates a chip wait (101_bounded_wait's rule)
template<>
struct Kvasir::Register::WaitPolicy<Kvasir::Tag::User> {
    using type = Kvasir::Register::OnTimeout::Log;
};

#include "Board.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Register/WaitLog.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootGuard.hpp>
#include <kvasir/Runtime/Check.hpp>
#include <kvasir/Runtime/ImageCheck.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace IC = Kvasir::ImageCheck;

template<>
struct Kvasir::Health::StarvationReaction<Kvasir::Tag::User> {
    using type = Kvasir::Health::OnStarvation::Ignore;
};

template<>
struct Kvasir::Check::SoftFailureReaction<Kvasir::Tag::User> {
    using type = Kvasir::Check::OnSoftFailure::Ignore;
};

template<>
struct Kvasir::ImageCheck::MismatchReaction<Kvasir::Tag::User> {
    using type = Kvasir::ImageCheck::OnMismatch::Ignore;
};

template<>
struct Kvasir::BootGuard::LimitReaction<Kvasir::Tag::User> {
    using type = Kvasir::BootGuard::OnLimit::Count;
};

struct GuardConfig {
    static constexpr std::uint16_t limit        = 1;
    static constexpr auto          healthyAfter = 30s;   // boot 1 ends in its panic well before
};

using Guard = Kvasir::BootGuard::Guard<GuardConfig, Clock>;

namespace { bool volatile beating = true; }   // namespace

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

using ImageCheck = IC::Checker<IC::Software<>, IC::EveryTurn<1024>>;

using Startup = Kvasir::Startup::Startup<
  HW::ClockSettings,
  Clock,
  HW::ComBackend,
  Guard,
  Kvasir::Boot::Report<>,
  FaultHandler,
  StackProtector,
  HW::LedPinConfig,
  Kvasir::Register::TimeoutReport,   // OnTimeout::Log's line, from the main loop
  Loop>;

struct HealthConfig {
    static constexpr auto period = 10ms;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

namespace {
using Resets  = Kvasir::Peripheral::RESETS::Registers<>;
using WaitLog = Kvasir::Register::OnTimeout::Log;

struct Tour {
    static constexpr std::uint32_t magicValue  = 0x1607'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7EE2U;
    std::uint32_t                  magic;
    std::uint32_t                  expect;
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
    UC_LOG_I("IGNORE|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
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
    Health::holdOff();   // a watchdog the last run left armed waits for the supervisor's first turn
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    // a printer that heard the announced reset reconnects after it (80_panic_reboot's rule)
    (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);

    if(tourBoot) {
        // boot 2: the guard judged boot 1's panic before main, at its limit, and OnLimit::Count counted it
        judge(Kvasir::BootGuard::OnLimit::Count::limits == 1U,
              "boot 2 starts at the guard's limit: counted once");
        while(true) {
            UC_LOG_I("IGNORE|DONE|ok={}|fail={}", tour.ok, tour.fail);
            runFor(2s);
            StackProtector::turn();
        }
    }

    tour.magic = Tour::magicValue;
    tour.ok    = 0;
    tour.fail  = 0;
    judge(Kvasir::BootGuard::OnLimit::Count::limits == 0U,
          "boot 1 below the guard's limit: not counted");

    // 1. two waits that time out: stored and counted in the wait, one line from the main-loop turn
    {
        using namespace Kvasir::Register;
        using Report      = Kvasir::Register::TimeoutReport;
        auto const before = WaitLog::timeouts;
        auto const shown  = Report::reported;
        auto const a      = waitUntil<Bound::Polls<100>>(isSet(Resets::RESET_DONE::spi1));
        auto const b      = waitUntil<Bound::Polls<100>>(isSet(Resets::RESET_DONE::spi1));
        bool const quiet  = Report::reported == shown;   // nothing written from inside the waits
        runFor(100ms);                                   // the turns: one warning for both
        judge(a.timedOut && b.timedOut && WaitLog::timeouts == before + 2U && quiet
                && Report::reported == WaitLog::timeouts,
              "two waits time out: counted in the wait, one line from the main loop");
    }

    // 2. the loop's check silent for 450 ms: ignored, the watchdog fed (else this boot would end here)
    runFor(1s);
    (void)Health::takeLastStarvation();
    beating = false;
    runFor(450ms);
    beating         = true;
    auto const last = Health::takeLastStarvation();
    runFor(1s);
    judge(last.has_value() && last->check == 0U,
          "a silent check: ignored, fed through it, the starvation record written");

    // 3. a failed soft check: its own line, false, no panic
    bool const soft = KVASIR_SOFT_CHECK(depth < 8U, "depth {} over 8", depth);
    judge(!soft, "a failed soft check: false, the run goes on");

    // 4. a corrupt image check pass: nothing but the result
#if defined(KVASIR_IMAGE_CRC_TEST) && KVASIR_IMAGE_CRC_TEST
    auto const& d = ImageCheck::descriptor();
    IC::Test::corruptNextPass(d.segments[0].address + d.segments[0].length / 2);
    auto const corrupt = ImageCheck::runPass();
    judge(corrupt == IC::Result::corrupt && ImageCheck::runPass() == IC::Result::ok,
          "a corrupt pass: ignored, the next clean");
#else
    UC_LOG_I("IGNORE|SKIP|image check: built without KVASIR_IMAGE_CRC_TEST");
#endif

    // 5. a failed run for the guard: the default reaction records the panic and reboots
    UC_LOG_I("IGNORE|STEP|a panic for the boot guard");
    tour.expect = Tour::expectValue;
    KVASIR_PANIC("tour: a failed run for the boot guard");
}

template struct Kvasir::Startup::Start<Startup>;
