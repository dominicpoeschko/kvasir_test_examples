// 156_chip_runtime: the chip runtime contract every chip package spells the same - Kvasir::Chip::debuggerPresent(),
// its functor for uc_log, Kvasir::Chip::reboot() and the port hook Kvasir::Port::Reboot<Tag::User> - and what the next boot says after a
// reboot. A tour across boots: boot 1 reboots through the function, boot 2 checks the reset cause and reboots through
// the port hook, boot 3 checks again and prints the tally.
// Judges itself: RUNTIME|DONE|ok=..|fail=..
//
// What it shows
//   - Chip::debuggerPresent() (chip/rp_common/DebuggerPresent.hpp): always true on the RP chips, a constant; the SAM
//     chips read DSU STATUSB.DBGPRES (samd21_bench `wdt`). Chip::DebuggerPresent is the functor a ComBackend takes
//     as uc_log's DebuggerPresentFunction.
//   - Chip::reboot() and Port::Reboot<Tag::User> (chip/rp_common/Reboot.hpp; the SDK names the hook through Port::LateT): Bootrom::reboot(), announced to the
//     log printer first; the next boot's PM::resetCause() is watchdog_timer (RP2350, the boot ROM's reboot) or
//     watchdog_force (RP2040, the raw watchdog trigger), PM::resetKind() watchdogTimeout / watchdogForced
//   - a tour across reboots kept in .noInit, as 80_panic_reboot: a flash, a power-on or a debugger reset starts over
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
constexpr bool rp2040 = Kvasir::Chip::part == Kvasir::Chip::Part::rp2040;

// what a reboot leaves in the reset cause (BootromReboot.hpp, Bootrom::reboot())
constexpr auto expectedCause
  = rp2040 ? Kvasir::PM::ResetCause::watchdogForce : Kvasir::PM::ResetCause::watchdogTimer;
constexpr auto expectedKind
  = rp2040 ? Kvasir::ResetKind::watchdogForced : Kvasir::ResetKind::watchdogTimeout;

// a constant on the RP chips: no "a probe was seen" bit (DebuggerPresent.hpp)
static_assert(Kvasir::Chip::debuggerPresent() && Kvasir::Chip::DebuggerPresent{}());

constexpr std::string_view nameOf(Kvasir::ResetKind k) {
    switch(k) {
    case Kvasir::ResetKind::powerOn:         return "powerOn";
    case Kvasir::ResetKind::brownOut:        return "brownOut";
    case Kvasir::ResetKind::external:        return "external";
    case Kvasir::ResetKind::watchdogTimeout: return "watchdogTimeout";
    case Kvasir::ResetKind::watchdogForced:  return "watchdogForced";
    case Kvasir::ResetKind::softwareRequest: return "softwareRequest";
    case Kvasir::ResetKind::debugger:        return "debugger";
    case Kvasir::ResetKind::unknown:         return "unknown";
    case Kvasir::ResetKind::lowPower:        return "lowPower";
    }
    return "?";
}

// The tour's place, kept in .noInit across the reboots it makes.
struct Tour {
    static constexpr std::uint32_t magicValue  = 0xC41B'0071U;
    static constexpr std::uint32_t expectValue = 0x5EB0'07EDU;   // a reboot of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  printerWasListening;
    std::uint32_t                  next;   // the step the next boot checks (1, 2), 0 = none
    std::uint32_t                  ok;
    std::uint32_t                  fail;
};

// volatile: uninitialised and read back after a reset
[[gnu::section(".noInit")]] Tour volatile tour;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("RUNTIME|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// the line has to leave before the reboot; the printer is told by reboot() itself
void beforeReboot(std::uint32_t next) {
    tour.next        = next;
    tour.expect      = Tour::expectValue;
    auto const until = Clock::now() + 50ms;
    while(Clock::now() < until) {}
    tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main

    UC_LOG_I("RUNTIME|DEBUGGER|present={}|functor={}",
             Kvasir::Chip::debuggerPresent(),
             Kvasir::Chip::DebuggerPresent{}());
    UC_LOG_I("RUNTIME|CAUSE|{}|kind={}", cause, nameOf(Kvasir::PM::resetKind()));

    // the marker alone makes a tour boot (set in the 50 ms before our reboot, cleared at every boot), so a reboot that
    // left the wrong cause is a FAIL, not a new tour
    bool const tourBoot
      = tour.magic == Tour::magicValue && tour.next != 0 && tour.expect == Tour::expectValue;
    tour.expect = 0;
    // a printer that heard the last reboot is away for its pause, then reconnects: the next reboot must not fall into
    // that reconnect (on the RP2040 the J-Link DLL then "rescues" the chip), so wait until it listens again
    if(tourBoot && tour.printerWasListening == 1U) {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    }

    if(!tourBoot) {
        UC_LOG_I("RUNTIME|START|reset cause {}: the tour starts", cause);
        tour.magic = Tour::magicValue;
        tour.next  = 0;
        tour.ok    = 0;
        tour.fail  = 0;
        judge(Kvasir::Chip::debuggerPresent(), "debuggerPresent() is true");
        // this boot may be one a printer's flash or reset started: its J-Link may still be reconnecting
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
        UC_LOG_I("RUNTIME|STEP|1|Chip::reboot()");
        beforeReboot(1);
        Kvasir::Chip::reboot();
    }

    auto const step = tour.next;
    judge(cause == expectedCause && Kvasir::PM::resetKind() == expectedKind,
          step == 1 ? "after Chip::reboot(): the reboot's reset cause"
                    : "after Port::Reboot<Tag::User>{}(): the reboot's reset cause");
    if(step == 1) {
        UC_LOG_I("RUNTIME|STEP|2|Port::Reboot<Tag::User>{{}}()");
        beforeReboot(2);
        Kvasir::Port::Reboot<Kvasir::Tag::User>{}();
    }
    tour.next = 0;
    UC_LOG_I("RUNTIME|DONE|ok={}|fail={}", tour.ok, tour.fail);

    HW::Every<Clock> heartbeat{1s};
    HW::Every<Clock> blink{500ms};
    std::uint32_t    beats{};
    while(true) {
        if(heartbeat.due()) { UC_LOG_I("RUNTIME|HEARTBEAT|{}", ++beats); }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
