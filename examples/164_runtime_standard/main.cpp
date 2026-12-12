// 164_runtime_standard: the boot report as a Startup entry, and the runtime most images want as one list entry -
// Kvasir::Runtime::Standard<Clock> = Fault::HandlerFor<>, StackProtector<>, a BootGuard::Guard and Boot::Report<>.
// A tour across one panic: boot 1 starts it and raises a panic, boot 2 finds the record already reported (taken
// before main) and the guard's verdict on it. Judges itself: RUNSTD|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Boot::Report<> (Runtime/BootReport.hpp): Boot::logBoot(PM::resetCause()) from its runtimeInit, so the
//     boot line ("boot: <version> reset cause: ...", then "the run before this one ended in a panic: ...") is the
//     first thing the image says, before main and its banner; main has no logBoot
//   - Kvasir::Runtime::Standard<Clock> (Runtime/Standard.hpp), a group entry (StartUp/Entry.hpp): Startup runs its
//     members in its place, every rule, hook and Extends is theirs (Startup::Entries names them)
//   - the order rule: the guard reads the panic and fault records, the report takes them; a guard after the report
//     does not compile (EXAMPLE164_GUARD_AFTER_REPORT)
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/Runtime/Standard.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock   = HW::SystickClock;
using Runtime = Kvasir::Runtime::Standard<Clock>;
using Guard   = Runtime::Guard;

#ifndef EXAMPLE164_GUARD_AFTER_REPORT
using Startup
  = Kvasir::Startup::Startup<HW::ClockSettings, Clock, HW::ComBackend, Runtime, HW::LedPinConfig>;
// The group is its members in its place: the list Startup runs is the spelled-out one, after the chip's own entry
// (Startup::ChipEntries: the RP chips' Clocks::DegradedBoot for the list's ClockSettings).
static_assert(
  std::is_same_v<Startup::Entries,
                 brigand::list<Kvasir::Clocks::DegradedBoot<HW::ClockSettings>,
                               Clock,
                               HW::ComBackend,
                               Kvasir::Fault::HandlerFor<>,
                               Kvasir::StackProtector<>,
                               Kvasir::BootGuard::Guard<Kvasir::Runtime::StandardGuardConfig,
                                                        Clock>,
                               Kvasir::Boot::Report<>,
                               HW::LedPinConfig>>);
#else
// fails: "a BootGuard::Guard after Boot::Report in a Startup list: ...: core 0 - Kvasir::BootGuard::Guard<...>"
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         Guard,
                                         HW::LedPinConfig>;
#endif

namespace {
namespace BG = Kvasir::BootGuard;

// The tour, kept in .noInit across the panic's reboot.
struct Tour {
    static constexpr std::uint32_t magicValue  = 0x5747'D164U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7164U;   // our panic is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  printerWasListening;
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
    UC_LOG_I("RUNSTD|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    // the boot line came from Boot::Report before this line
    HW::logBoardBanner();
    auto const cause    = Kvasir::PM::resetCause();
    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    if(tourBoot && tour.printerWasListening == 1U) {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    }

    // whatever the run before left, the report took it before main
    bool const  panicLeft = Kvasir::Panic::takeLastPanic().has_value();
    bool const  faultLeft = Kvasir::Fault::takeLastFault().has_value();
    auto const& r         = Guard::report();

    if(!tourBoot) {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
        UC_LOG_I("164_runtime_standard: reset cause {}: the tour starts", cause);
        tour.magic = Tour::magicValue;
        tour.ok    = 0;
        tour.fail  = 0;
        judge(!panicLeft && !faultLeft, "no record left for main");
        BG::state.store(BG::State{});             // a known start for the guard: no failures
        auto const until = Clock::now() + 50ms;   // the lines leave first
        while(Clock::now() < until) {}
        tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
        tour.expect              = Tour::expectValue;
        KVASIR_PANIC("164: on purpose");
    }

    judge(!panicLeft && !faultLeft, "the report took the panic record before main");
    judge(r.verdict == BG::Verdict::failure && r.state.consecutive == 1
            && static_cast<BG::Failure>(r.state.lastFailure) == BG::Failure::panic,
          "the guard saw the panic before the report took it");
    UC_LOG_I("RUNSTD|DONE|ok={}|fail={}", tour.ok, tour.fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::run<
          Kvasir::Hook::MainLoop>();   // StackProtector's check, the guard's healthyAfter
    }
}

template struct Kvasir::Startup::Start<Startup>;
