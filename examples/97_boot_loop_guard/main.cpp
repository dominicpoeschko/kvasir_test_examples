// 97_boot_loop_guard: a boot loop, caught (Kvasir::BootGuard, kvasir/Runtime/BootGuard.hpp). A tour across boots:
// three panics in a row reach the guard's limit and its SafeMode policy; a run that lasts its healthyAfter time
// resets the count; a planned reboot is not counted; a watchdog hang is, twice in a row; a reset of the cores alone
// (SYSRESETREQ, as a debugger's reset or flash) right after them is not. Judges itself: BOOTGUARD|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::BootGuard::Guard<Config, Clock> in the Startup list right after the log backend: at every boot it
//     judges the run before this one from the panic and fault records and the chip's reset kind - without taking
//     them, Boot::Report (listed after it) still reports them - and keeps its count in a CRC-checked .noInit record
//   - the reaction at the limit, the hook LimitReaction: OnLimit::SafeMode here (a flag the application asks); Log,
//     Panic and Halt<Startup, Stop> are the others (with a gated watchdog Stop is the Health::Supervisor: 144)
//   - Guard::markHealthy() through healthyAfter (the guard's MainLoop turn), Guard::plannedReset() before a
//     deliberate reboot, Guard::inSafeMode() / leaveSafeMode()
//   - Kvasir::PM::resetKind() (chip packages): the RP2350's bootrom reboot is a watchdog timeout, so the planned
//     one says so; a SYSRESETREQ is softwareRequest (neutral) on both RP chips, also right after a watchdog reset -
//     the RP2350 clears REASON, the RP2040 keeps it and tells the reset by its clocks (chip_rp_common
//     ResetCauseRules.hpp)
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <core/SystemControl.hpp>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootGuard.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

struct GuardConfig {
    static constexpr std::uint16_t limit        = 3;
    static constexpr auto          healthyAfter = 2s;
};

using Guard = Kvasir::BootGuard::Guard<GuardConfig, Clock>;

template<>
struct Kvasir::BootGuard::LimitReaction<Kvasir::Tag::User> {
    using type = Kvasir::BootGuard::OnLimit::SafeMode;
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

struct HangConfig {
    static constexpr auto clockSpeed   = HW::crystalSpeed;
    static constexpr auto overrunTime  = std::chrono::milliseconds{500};
    static constexpr bool pauseOnDebug = false;
};

using HangWatchdog = Kvasir::Watchdog<HangConfig>;

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::HangWatchdog;
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Guard,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
namespace BG = Kvasir::BootGuard;

// how long the boot after the second watchdog hang waits for a debugger reset before it resets the cores itself
constexpr auto coresOnlyWindow = 4s;

enum class Phase : std::uint32_t {
    start,
    loop1,
    loop2,
    loop3,
    planned,
    hang,
    hang2,
    coresOnly,
    done
};

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xB007'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED3U;   // a reset of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  printerWasListening;
    std::uint32_t                  phase;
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
    auto const& r = Guard::report();
    UC_LOG_I("BOOTGUARD|CHECK|{}|verdict={}|consecutive={}|total={}|{}",
             what,
             BG::name(r.verdict),
             r.state.consecutive,
             r.state.total,
             std::string_view{good ? "ok" : "FAIL"});
}

// the next phase, then a reset of ours: the next boot is a tour boot
void next(Phase p) {
    tour.phase       = static_cast<std::uint32_t>(p);
    auto const until = Clock::now() + 50ms;   // the log lines leave first
    while(Clock::now() < until) {}
    tour.expect              = Tour::expectValue;
    tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
}
}   // namespace

int main() {
    HangWatchdog::disarm();   // the RP2350's bootrom reboot leaves the watchdog running
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer
                           || cause == Kvasir::PM::ResetCause::coreReset)
                       && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    if(tourBoot && tour.printerWasListening == 1U) {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    }

    auto const& r     = Guard::report();
    auto const  phase = tourBoot ? static_cast<Phase>(tour.phase) : Phase::start;
    switch(phase) {
    case Phase::start:
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
        UC_LOG_I("97_boot_loop_guard: the tour starts (limit {}, healthy after {})",
                 GuardConfig::limit,
                 GuardConfig::healthyAfter);
        tour.magic = Tour::magicValue;
        tour.ok    = 0;
        tour.fail  = 0;
        BG::state.store(BG::State{});   // a known start: no failures, no flags
        next(Phase::loop1);
        KVASIR_PANIC("boot loop on purpose: 1");
    case Phase::loop1:
        judge(r.verdict == BG::Verdict::failure && r.state.consecutive == 1, "loop1");
        next(Phase::loop2);
        KVASIR_PANIC("boot loop on purpose: 2");
    case Phase::loop2:
        judge(r.verdict == BG::Verdict::failure && r.state.consecutive == 2, "loop2");
        next(Phase::loop3);
        KVASIR_PANIC("boot loop on purpose: 3");
    case Phase::loop3:
        {
            judge(r.verdict == BG::Verdict::failure && r.state.consecutive == 3 && r.atLimit(),
                  "loop3, at the limit");
            judge(Guard::inSafeMode(), "SafeMode policy ran");
            Guard::leaveSafeMode();
            // a healthy run: the guard's MainLoop turn marks it after healthyAfter
            auto const until = Clock::now() + GuardConfig::healthyAfter + 500ms;
            while(Clock::now() < until) { Startup::run<Kvasir::Hook::MainLoop>(); }
            auto const s = BG::state.load();
            judge(s && s->consecutive == 0 && s->total == 3 && !Guard::inSafeMode(),
                  "healthy after 2s");
            next(Phase::planned);
            Guard::plannedReset();
            Kvasir::Bootrom::reboot();
        }
    case Phase::planned:
        judge(r.verdict == BG::Verdict::planned && r.state.consecutive == 0,
              "planned reboot not counted");
        next(Phase::hang);
        // a reset nobody calls reboot() for: the printer must stay off the chip through it (on the RP2040 a probe
        // access while it reboots parks core 0 in the boot ROM) - the watchdog's 500 ms plus the boot after it
        (void)Kvasir::AnnouncedReset::announce(1'500);
        HangWatchdog::arm();
        while(true) {}   // never fed: a hang
    case Phase::hang:
        judge(r.verdict == BG::Verdict::failure && r.state.consecutive == 1 && r.state.total == 4,
              "watchdog hang counted");
        next(Phase::hang2);
        (void)Kvasir::AnnouncedReset::announce(1'500);
        HangWatchdog::arm();
        while(true) {}   // the same hang again: a watchdog boot loop
    case Phase::hang2:
        judge(r.verdict == BG::Verdict::failure && r.state.consecutive == 2 && r.state.total == 5,
              "watchdog boot loop counted");
        // a reset of the cores alone - a debugger's reset (`kvasir_bench.py reset` in this window) or, without one,
        // the image's own SYSRESETREQ, the same AIRCR write: REASON still says watchdog on the RP2040. No MainLoop turn
        // meanwhile: the guard's healthyAfter would close the run as healthy.
        next(Phase::coresOnly);
        UC_LOG_I("BOOTGUARD|WAIT|a debugger reset now, else SYSRESETREQ in {}", coresOnlyWindow);
        {
            auto const until = Clock::now() + coresOnlyWindow;
            while(Clock::now() < until) {}
        }
        Kvasir::SystemControl::resetNow();
    case Phase::coresOnly:
        judge(r.verdict == BG::Verdict::neutral && r.state.consecutive == 2 && r.state.total == 5
                && cause == Kvasir::PM::ResetCause::coreReset,
              "cores-only reset after a watchdog reset not counted");
        [[fallthrough]];
    case Phase::done:
        tour.phase = static_cast<std::uint32_t>(Phase::done);
        UC_LOG_I("BOOTGUARD|DONE|ok={}|fail={}", tour.ok, tour.fail);
        break;
    }

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
