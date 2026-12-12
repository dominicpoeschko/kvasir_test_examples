// 144_boot_guard_halt: a boot loop that ends in a halt next to a gated watchdog (BootGuard::OnLimit::Halt<Startup,
// Stop>, kvasir/Runtime/BootGuardRules.hpp). Three failed runs in a row - two panics and a starved check, each run with
// a health-supervised, gated watchdog armed - reach the guard's limit; at the next boot the guard's Halt policy runs before main: the SafeState hook
// (LED off), the watchdog stopped through the supervisor's holdOff(), then wfi for good. A reset that is no power-on
// leaves it halted ("still halted"); a power-on, or a cleared record, ends it. The boot after the record is cleared judges the
// tour: HALT|DONE|ok=..|fail=..
//
// What it shows
//   - the third failed run is a starved health check: the supervisor's StopFeeding, the watchdog's own reset
//   - the watchdog runs when the halt has to stop it: it is in the Startup list, whose enable step arms it at every
//     boot before the guard's runtimeInit (main's Health::holdOff() stops it again in every other boot)
//   - LimitReaction = OnLimit::Halt<Startup, Health>: with a gated watchdog (Config::gatedFeed) the 2nd parameter is
//     the Health::Supervisor that owns it - its holdOff() is the keyed disarm, valid here because the guard's
//     runtimeInit runs before the supervisor's first service(). Halt<Startup, Watchdog> with a gated watchdog does
//     not compile ("takes the health supervisor's FeedKey"); an unstoppable one neither ("cannot be stopped")
//   - the halt holds: no watchdog reset afterwards (the tour counts the halts in .noInit: a reboot in between
//     would add one), and the watchdog was running when Halt stopped it (CTRL.ENABLE read in the SafeState hook)
//   - the guard's persistent `halted` flag: a debugger reset gives "still halted" and the policy again; a power-on
//     clears it (Rules::resetOnPowerOn), on the bench a cleared record does (the README: kvasir_bench.py poke)
//   - Hook::SafeState: what Halt runs first, register writes and a read only
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootGuard.hpp>
#include <kvasir/StartUp/SafeState.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
// what the tour keeps across its boots, the halted ones included
struct Tour {
    static constexpr std::uint32_t magicValue = 0xB007'4A17U;
    static constexpr std::uint32_t expectNext = 0xE7EC'7ED5U;   // a panic of ours is under way
    static constexpr std::uint32_t expectHalt = 0xE7EC'4A17U;   // the next boot halts
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  printerWasListening;
    std::uint32_t                  phase;
    std::uint32_t                  ok;
    std::uint32_t                  fail;
    std::uint32_t                  halts;   // SafeState runs of Halt, counted by the hook
    std::uint32_t watchdogAtHalt;           // WATCHDOG CTRL.ENABLE as the last halt found it
};

[[gnu::section(".noInit")]] Tour volatile tour;
}   // namespace

// written by the bench (kvasir_bench.py poke ... releaseHalt 0x60D0) once the halt has been looked at: the next boot
// judges the tour. Without it a boot after a halt - a flash, a power-on - starts a new tour.
constexpr std::uint32_t releaseHaltValue = 0x60D0U;
extern std::uint32_t volatile releaseHalt;   // a plain name for the bench (no anonymous namespace)
[[gnu::section(".noInit")]] std::uint32_t volatile releaseHalt;

namespace {
// set by the image's fatal start (below): the safe state runs on a fatal path, not for Halt
bool volatile onFatalPath = false;
}   // namespace

// Halt's first step: the outputs off. Register writes and one read, no waiting, no log (Hooks.hpp). The image's
// fatal start runs it too (every panic, the starvation): only Halt's runs are counted.
struct SafeOutputs {
    static void safeState() {
        apply(clear(HW::Pin::led{}));
        if(onFatalPath) { return; }
        using WD            = Kvasir::Peripheral::WATCHDOG::Registers<>;
        tour.watchdogAtHalt = get<0>(apply(read(WD::CTRL::enable))) ? 1U : 0U;
        tour.halts          = tour.halts + 1;
    }

    using Extends = Kvasir::Startup::Extend<Kvasir::Hook::SafeState, &safeState>;
};

struct LoopHealth {
    static constexpr std::string_view name        = "loop";
    static constexpr auto             maxInterval = 300ms;
};

struct LoopCheck {
    using Extends = brigand::list<Kvasir::Health::Check<LoopHealth>>;
};

struct WatchdogConfig {
    static constexpr auto clockSpeed   = HW::crystalSpeed;
    static constexpr auto overrunTime  = std::chrono::milliseconds{1000};
    static constexpr bool pauseOnDebug = false;   // the printer reads over SWD all the time
    static constexpr bool gatedFeed    = true;    // only the supervisor feeds, arms and disarms it
};

using Watchdog = Kvasir::Watchdog<WatchdogConfig>;

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::Watchdog;
};

struct GuardConfig {
    static constexpr std::uint16_t limit = 3;
};

using Guard = Kvasir::BootGuard::Guard<GuardConfig, Clock>;

// The watchdog is in the list on purpose: its enable step arms it at every boot, before the runtime inits, so it runs
// when the guard's Halt policy has to stop it (main's Health::holdOff() stops it in every other boot). A watchdog reset
// or a panic's reboot leaves the RP2350's watchdog stopped (measured: CTRL.ENABLE 0 at the guard), which would make the
// stop a no-op nobody could see.
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Watchdog,
                                         HW::ComBackend,
                                         Guard,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         SafeOutputs,
                                         LoopCheck>;

// The list extends Hook::SafeState, so it names a fatal start that runs it (Start<> checks): here one of the image's
// own, which marks the fatal path first and then runs the image's safe state (both cores' entries).
struct MarkThenSafeState {
    static void operator()() {
        onFatalPath = true;
        Kvasir::Startup::SafeStateOf<::Startup>{}();
    }
};

template<>
struct Kvasir::Panic::FatalStartReaction<Kvasir::Tag::User> {
    using type = MarkThenSafeState;
};

struct HealthConfig {
    static constexpr auto period = 10ms;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

// the policy at the limit: the outputs off, the gated watchdog stopped by its supervisor, wfi. `::` because inside
// the specialisation Startup and Health name the namespaces Kvasir::Startup and Kvasir::Health.
template<>
struct Kvasir::BootGuard::LimitReaction<Kvasir::Tag::User> {
    using type = Kvasir::BootGuard::OnLimit::Halt<::Startup, ::Health>;
};

// the panic steps: record (the guard's evidence), then reboot
struct RebootOnPanic {
    [[noreturn]] static void operator()(Kvasir::Panic::Info const& info) {
        Kvasir::Panic::record(info);
        Kvasir::Bootrom::reboot();
    }
};

template<>
struct Kvasir::Panic::PanicReaction<Kvasir::Tag::User> {
    using type = RebootOnPanic;
};

namespace {
namespace BG = Kvasir::BootGuard;

enum class Phase : std::uint32_t { start, loop1, loop2, halting, done };

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    auto const& r = Guard::report();
    UC_LOG_I("HALT|CHECK|{}|verdict={}|consecutive={}|halts={}|watchdog at halt={}|{}",
             what,
             BG::name(r.verdict),
             r.state.consecutive,
             tour.halts,
             tour.watchdogAtHalt,
             std::string_view{good ? "ok" : "FAIL"});
}

// a run under the supervisor: the watchdog armed (its first service()) and fed
void runSupervised(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {
        Kvasir::Health::checkIn<LoopHealth>();
        Startup::run<Kvasir::Hook::MainLoop>();
        Health::service();
    }
}

// the next phase, then a panic of ours: the next boot is a tour boot
[[noreturn]] void panicInto(Phase         p,
                            std::uint32_t expect) {
    tour.phase       = static_cast<std::uint32_t>(p);
    auto const until = Clock::now() + 50ms;   // the log lines leave first
    while(Clock::now() < until) { Health::service(); }
    tour.expect              = expect;
    tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
    KVASIR_PANIC("boot loop on purpose");
}
}   // namespace

int main() {
    Health::
      holdOff();   // the reboot of a panic leaves the watchdog running; the supervisor arms it again
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    Health::
      logReport();   // the starvation that ended the third failed run, at the boot after the halt
    bool const ours     = tour.magic == Tour::magicValue;
    bool const tourBoot = ours && tour.expect == Tour::expectNext
                       && (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer);
    // main never runs at the halting boot; this is the boot after the record was cleared (any reset kind)
    bool const afterHalt
      = ours && tour.expect == Tour::expectHalt && releaseHalt == releaseHaltValue;
    tour.expect = 0;
    releaseHalt = 0;
    if(tourBoot && tour.printerWasListening == 1U) {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    }

    auto const& r     = Guard::report();
    auto const  phase = afterHalt ? Phase::halting
                      : tourBoot  ? static_cast<Phase>(tour.phase)
                                  : Phase::start;
    switch(phase) {
    case Phase::start:
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
        UC_LOG_I(
          "144_boot_guard_halt: the tour starts (limit {}, a gated watchdog of {} under a "
          "supervisor)",
          GuardConfig::limit,
          WatchdogConfig::overrunTime);
        tour.magic          = Tour::magicValue;
        tour.ok             = 0;
        tour.fail           = 0;
        tour.halts          = 0;
        tour.watchdogAtHalt = 0;
        BG::state.store(BG::State{});   // a known start: no failures, no flags
        runSupervised(200ms);
        panicInto(Phase::loop1, Tour::expectNext);
    case Phase::loop1:
        judge(r.verdict == BG::Verdict::failure && r.state.consecutive == 1, "loop1");
        runSupervised(200ms);
        panicInto(Phase::loop2, Tour::expectNext);
    case Phase::loop2:
        judge(r.verdict == BG::Verdict::failure && r.state.consecutive == 2, "loop2");
        UC_LOG_I(
          "HALT|STEP|the third failure, a starved check: the watchdog bites, the next boot reaches "
          "the limit "
          "and halts (LED off, the watchdog stopped, no reboot)");
        runSupervised(200ms);
        tour.phase  = static_cast<std::uint32_t>(Phase::halting);
        tour.expect = Tour::expectHalt;
        // the loop's check no longer checks in: the supervisor's StopFeeding policy logs and records it, announces
        // the reset to the printer and stops feeding; the running watchdog then bites
        while(true) { Health::service(); }
    case Phase::halting:
        judge(r.verdict == BG::Verdict::fresh, "the record cleared: a fresh start");
        // each halt counted once by the SafeState hook: the limit, then 'still halted' after the bench's reset; no
        // watchdog reboot while halted is the bench's check (no boot line within 3 x the watchdog's time)
        judge(tour.halts >= 2, "halted at the limit, and again after a reset (still halted)");
        judge(tour.watchdogAtHalt == 1, "the gated watchdog was running when Halt stopped it");
        tour.phase = static_cast<std::uint32_t>(Phase::done);
        UC_LOG_I("HALT|DONE|ok={}|fail={}", tour.ok, tour.fail);
        break;
    case Phase::done: break;
    }

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Kvasir::Health::checkIn<LoopHealth>();
        Startup::run<Kvasir::Hook::MainLoop>();
        Health::service();
    }
}

template struct Kvasir::Startup::Start<Startup>;
