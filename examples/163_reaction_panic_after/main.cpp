// 163_reaction_panic_after: the PanicAfter<N> reactions and the Call<&fn> of a panic and of a fault, each through its
// component's late hook (the table in kvasir/Port/Hooks.hpp). A tour across five reboots: a register wait, a soft
// check and a health check each go on at their first event and panic at the second in a row; those three failed runs
// bring the boot guard (limit 2) to its limit, where its PanicAfter<2> lets the first boot go on and panics in the
// second; the last step is a fault. Every panic ends in OnPanic::Call<&onPanic> (record, note the cause, reboot), the
// fault in OnFault::Call<&onFault>. Judged on the board: AFTER|DONE|ok=..|fail=..
//
// What it shows
//   - Register::WaitPolicy = OnTimeout::PanicAfter<2>: a timed-out wait returns its WaitResult, the second timeout in a
//     row panics (Cause::timeout, the register's address); a wait that holds starts the count again (every chip wait)
//   - Check::SoftFailureReaction = OnSoftFailure::PanicAfter<2>: the first failure of this run returns false, the
//     second panics (Cause::checkFailed)
//   - Health::StarvationReaction = OnStarvation::PanicAfter<2>: the first starvation of this run an error line, the
//     watchdog fed and a fresh window; the second its crit line and the panic (Cause::healthCheck, the check's index)
//   - BootGuard::LimitReaction = OnLimit::PanicAfter<2>: the first boot at the limit goes on, the second in a row
//     panics (Cause::bootLoop) - before main, from the guard's runtimeInit; onPanic clears the guard's record then, or
//     the next boot would be at the same count again
//   - Panic::PanicReaction = OnPanic::Call<&onPanic>: the record, then the application's [[noreturn]] function
//   - Fault::FaultReaction = OnFault::Call<&onFault>: the fault record and the clean-up, then the application's
//     function
#include <cstdint>
#include <kvasir/Register/Wait.hpp>
#include <kvasir/StartUp/StartUp.hpp>

// before anything instantiates a chip wait (101_bounded_wait's rule)
template<>
struct Kvasir::Register::WaitPolicy<Kvasir::Tag::User> {
    using type = Kvasir::Register::OnTimeout::PanicAfter<2>;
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
enum class Step : std::uint32_t { start, wait, soft, health, guard, fault, done };

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xAF7E'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7EF3U;
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  step;   // the step the run before set off
    std::uint32_t                  ok;
    std::uint32_t                  fail;
    std::uint32_t                  panics;   // onPanic's notes, in order
    std::uint32_t                  cause[6];
    std::uint32_t                  detail[6];
    std::uint32_t                  faults;   // onFault
    std::uint32_t                  firstWaitReturned;
};

[[gnu::section(".noInit")]] Tour volatile tour;

[[noreturn]] void onPanic(Kvasir::Panic::Info const& info) {
    std::uint32_t const n = tour.panics;
    if(n < 6) {
        tour.cause[n]  = static_cast<std::uint32_t>(info.cause);
        tour.detail[n] = info.detail;
    }
    tour.panics = n + 1;
    // the guard's own panic is not counted again: without this every boot would be at the same count and panic
    if(info.cause == Kvasir::Panic::Cause::bootLoop) { Kvasir::BootGuard::state.clear(); }
    Kvasir::Chip::reboot();
}

[[noreturn]] void onFault() {
    tour.faults = tour.faults + 1;
    Kvasir::Chip::reboot();
}
}   // namespace

template<>
struct Kvasir::Panic::PanicReaction<Kvasir::Tag::User> {
    using type = Kvasir::Panic::OnPanic::Call<&onPanic>;
};

template<>
struct Kvasir::Fault::FaultReaction<Kvasir::Tag::User> {
    using type = Kvasir::Fault::OnFault::Call<&onFault>;
};

template<>
struct Kvasir::Check::SoftFailureReaction<Kvasir::Tag::User> {
    using type = Kvasir::Check::OnSoftFailure::PanicAfter<2>;
};

template<>
struct Kvasir::Health::StarvationReaction<Kvasir::Tag::User> {
    using type = Kvasir::Health::OnStarvation::PanicAfter<2>;
};

template<>
struct Kvasir::BootGuard::LimitReaction<Kvasir::Tag::User> {
    using type = Kvasir::BootGuard::OnLimit::PanicAfter<2>;
};

struct GuardConfig {
    static constexpr std::uint16_t limit        = 2;
    static constexpr auto          healthyAfter = 30s;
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
using Kvasir::Panic::Cause;

constexpr std::uint32_t resetDoneAddress = Kvasir::Register::RegisterTraits<
  std::remove_cvref_t<decltype(Resets::RESET_DONE::spi1)>>::address;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("AFTER|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

bool panicked(std::uint32_t n,
              Cause         cause) {
    return tour.panics > n && tour.cause[n] == static_cast<std::uint32_t>(cause);
}

void runFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {
        Startup::run<Kvasir::Hook::MainLoop>();
        Health::service();
    }
}

std::uint32_t volatile depth = 9;

void setOff(Step s) {
    tour.step   = static_cast<std::uint32_t>(s);
    tour.expect = Tour::expectValue;
}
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

    auto const previous = tourBoot ? static_cast<Step>(tour.step) : Step::start;
    Step       next     = Step::done;
    switch(previous) {
    case Step::start:
        tour.magic             = Tour::magicValue;
        tour.ok                = 0;
        tour.fail              = 0;
        tour.panics            = 0;
        tour.faults            = 0;
        tour.firstWaitReturned = 0;
        // the guard's count must start fresh (a power-on, or the bench's poke of BootGuard::state, README): clearing
        // it here would also clear this run's own open mark, and the guard would not count it
        next = Step::wait;
        break;
    case Step::wait:
        judge(
          tour.firstWaitReturned == 1U && panicked(0, Cause::timeout)
            && tour.detail[0] == resetDoneAddress,
          "wait: the first timeout returned, the second in a row panicked (timeout, RESET_DONE)");
        next = Step::soft;
        break;
    case Step::soft:
        judge(panicked(1, Cause::checkFailed),
              "soft check: the first failure false, the second panicked");
        judge(Kvasir::BootGuard::state.load() && Kvasir::BootGuard::state.load()->consecutive == 2U,
              "the guard: the first boot at its limit (2 failed runs) went on");
        next = Step::health;
        break;
    case Step::guard:
        // the health step's run ended in its panic, the boot after it in the guard's, before main
        judge(panicked(2, Cause::healthCheck) && tour.detail[2] == 0U,
              "health: the first starvation fed, the second panicked (healthCheck, check 0)");
        judge(panicked(3, Cause::bootLoop) && tour.detail[3] == 3U,
              "the guard: the second boot at its limit panicked (bootLoop, 3 failed runs)");
        next = Step::fault;
        break;
    case Step::fault:
        judge(tour.faults == 1U, "fault: onFault called once (after the record)");
        next = Step::done;
        break;
    default: next = Step::done; break;
    }

    if(next == Step::done) {
        while(true) {
            UC_LOG_I("AFTER|DONE|ok={}|fail={}", tour.ok, tour.fail);
            runFor(2s);
            StackProtector::turn();
        }
    }

    runFor(500ms);
    UC_LOG_I("AFTER|STEP|{}", static_cast<std::uint32_t>(next));
    // the panic's reboot comes from onPanic: the tour boot after it must recognise itself
    setOff(next == Step::health ? Step::guard : next);
    switch(next) {
    case Step::wait:
        {
            using namespace Kvasir::Register;
            auto const first       = waitUntil<Bound::Polls<100>>(isSet(Resets::RESET_DONE::spi1));
            tour.firstWaitReturned = first.timedOut ? 1U : 0U;
            (void)waitUntil<Bound::Polls<100>>(
              isSet(Resets::RESET_DONE::spi1));   // the second in a row: the panic
            break;
        }
    case Step::soft:
        if(!KVASIR_SOFT_CHECK(depth < 8U, "first of two")) {
            (void)KVASIR_SOFT_CHECK(depth < 4U, "second of two");
        }
        break;
    case Step::health:
        beating = false;
        runFor(3s);   // starved at ~110 ms (fed, a fresh window), again at ~220 ms: the panic
        break;
    case Step::fault: asm volatile("udf #0"); break;
    default:          break;
    }
    judge(false, "the step did not end the run");
    while(true) {
        UC_LOG_I("AFTER|DONE|ok={}|fail={}", tour.ok, tour.fail);
        runFor(2s);
    }
}

template struct Kvasir::Startup::Start<Startup>;
