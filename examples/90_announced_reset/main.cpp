// 90_announced_reset: the handshake that keeps a log printer off the chip while the firmware resets
// itself (Kvasir_SDK Runtime/AnnouncedReset.hpp), checked from the firmware's side across the resets it
// makes. A tour over boots like 80/89: each boot judges the step before it, then sets off the next.
// One `ANNOUNCE|CHECK|name|measured|expected|ok/FAIL` line per check, `ANNOUNCE|DONE|ok=..|failed=..`
// at the end.
//
// What it shows
//   - AnnouncedReset::announce(): with a printer listening it returns `acknowledged` once the printer
//     is off the chip; the reset follows at once
//   - announce(stayAway): a reset that comes later (a watchdog left to run out) asks the printer to
//     stay away longer than its default 1.5 s - the request's upper half (nextRequest)
//   - printerListening() / waitForPrinter(): the boot after the reset sees the printer come back and
//     arm the block again; how long that took is the printer's pause, measured on the chip
//   - why it matters: on the RP2040 a J-Link access while the chip resets itself makes the DLL
//     "recover" it through the Rescue DP, and the boot ROM parks the core. A tour that gets to
//     DONE on the Pico is the proof.
//
// Without a printer every check that needs one is a SKIP: announce() returns `notArmed` at once.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
namespace AR = Kvasir::AnnouncedReset;

template<std::int64_t OverrunUs>
struct WatchdogConfig {
    static constexpr auto clockSpeed   = HW::crystalSpeed;   // clk_ref, which the tick divides
    static constexpr auto overrunTime  = std::chrono::microseconds{OverrunUs};
    static constexpr bool pauseOnDebug = false;   // the printer's RTT reads must not pause it
};

using W1s = Kvasir::Watchdog<WatchdogConfig<1'000'000>>;
using W2s = Kvasir::Watchdog<WatchdogConfig<2'000'000>>;

enum class Reset : std::uint8_t { trigger, watchdog };

struct Step {
    std::string_view          what;
    std::chrono::milliseconds stayAway;   // what announce() asks for (0: the printer's 1.5 s)
    Reset                     reset;
    std::uint32_t             awayMinMs;   // the printer's time away, from this boot's start
    std::uint32_t             awayMaxMs;
};

// The printer's pause starts at its ack. The firmware then waits a grace for the printer's
// JLINK_Close (AnnouncedReset defaultPolls().grace: >= 0.1 s at the chip's fastest clock, ~0.2 s on the
// RP2040 at 125 MHz) and resets; this boot starts a few ms later (trigger) or 2 s later (the
// watchdog step). After the pause the printer connects and arms the block (~50-300 ms). So the time
// from this boot's start to the printer listening again is pause - grace - (2 s) + reconnect.
// The lower bounds leave the grace and 0.3 s; a pause the firmware's request did not lengthen
// fails step 1.
constexpr std::array steps{
  Step{    "default_pause", 0s,  Reset::trigger, 1'000, 4'000},
  Step{     "stay_away_4s", 4s,  Reset::trigger, 3'500, 6'500},
  Step{"watchdog_after_4s", 4s, Reset::watchdog, 1'500, 4'500},
};

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xA22E'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED0U;   // a reset of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  next;   // the step the next boot judges is next - 1
    std::uint32_t                  ok;
    std::uint32_t                  failed;
    std::uint32_t                  skipped;
    std::uint32_t                  listening;   // a printer listened when the step announced
    std::uint32_t                  outcome;     // what announce() returned there
};

// volatile: uninitialised and read back after a reset (LTO would narrow it otherwise)
[[gnu::section(".noInit")]] Tour volatile tour;

void tally(bool ok) {
    if(ok) {
        tour.ok = tour.ok + 1;
    } else {
        tour.failed = tour.failed + 1;
    }
}

void checkRange(std::string_view name,
                std::int64_t     measured,
                std::int64_t     lo,
                std::int64_t     hi,
                std::string_view unit) {
    bool const ok = lo <= measured && measured <= hi;
    tally(ok);
    if(ok) {
        UC_LOG_I("ANNOUNCE|CHECK|{}|{}{}|{}..{}{}|ok", name, measured, unit, lo, hi, unit);
    } else {
        UC_LOG_E("ANNOUNCE|CHECK|{}|{}{}|{}..{}{}|FAIL", name, measured, unit, lo, hi, unit);
    }
}

void checkEq(std::string_view name,
             std::uint32_t    measured,
             std::uint32_t    expected) {
    bool const ok = measured == expected;
    tally(ok);
    if(ok) {
        UC_LOG_I("ANNOUNCE|CHECK|{}|{}|{}|ok", name, measured, expected);
    } else {
        UC_LOG_E("ANNOUNCE|CHECK|{}|{}|{}|FAIL", name, measured, expected);
    }
}

void skip(std::string_view name) {
    tour.skipped = tour.skipped + 1;
    UC_LOG_I("ANNOUNCE|SKIP|{}|no printer listened when the step announced", name);
}

// How long from this boot's start until a printer arms the block (bounded: none may come).
std::int64_t msUntilPrinterListens(std::chrono::milliseconds bound) {
    while(!AR::printerListening() && Clock::now().time_since_epoch() < bound) {}
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
      .count();
}

void judge(std::uint32_t k) {
    auto const& step = steps[k];
    // Wait for the printer before the first log line: lines written while it is away are lost
    // with the next reset's ring (and only a listening printer can be measured).
    auto const awayMs = msUntilPrinterListens(10s);
    UC_LOG_I("ANNOUNCE|JUDGE|{}|{}", k, step.what);
    if(tour.listening != 1U) {
        skip(step.what);
        return;
    }
    checkEq("acknowledged", tour.outcome, static_cast<std::uint32_t>(AR::Outcome::acknowledged));
    checkEq("printer_back", AR::printerListening() ? 1U : 0U, 1U);
    checkRange(step.what, awayMs, step.awayMinMs, step.awayMaxMs, " ms");
    auto const cause = Kvasir::PM::resetCause();
    auto const want  = step.reset == Reset::trigger ? Kvasir::PM::ResetCause::watchdogForce
                                                    : Kvasir::PM::ResetCause::watchdogTimer;
    checkEq("reset_cause", static_cast<std::uint32_t>(cause), static_cast<std::uint32_t>(want));
}

[[noreturn]] void setOff(std::uint32_t k) {
    auto const& step = steps[k];
    UC_LOG_I("ANNOUNCE|STEP|{}|{}|stay away {} ms", k, step.what, step.stayAway.count());
    {
        auto const until = Clock::now() + 50ms;   // the line has to leave first
        while(Clock::now() < until) {}
    }
    tour.listening = AR::printerListening() ? 1U : 0U;
    tour.expect    = Tour::expectValue;
    if(step.reset == Reset::trigger) {
        tour.outcome = static_cast<std::uint32_t>(AR::announce(step.stayAway));
        W1s::trigger();
    }
    tour.outcome = static_cast<std::uint32_t>(AR::announce(step.stayAway));
    W2s::arm();
    W2s::feed();
    while(true) {}   // not fed: the watchdog resets the chip 2 s after the announcement
}
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

int main() {
    W1s::disarm();   // a timeout's watchdog stays ENABLED across the reset (89_watchdog_check)
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main

    // REASON alone does not make a tour boot (a flash leaves it on the RP2040): the marker does.
    bool const watchdogCause = cause == Kvasir::PM::ResetCause::watchdogForce
                            || cause == Kvasir::PM::ResetCause::watchdogTimer;
    bool const ours          = watchdogCause && tour.magic == Tour::magicValue
                            && tour.expect == Tour::expectValue && tour.next != 0
                            && tour.next <= steps.size();
    tour.expect              = 0;

    if(ours) {
        judge(tour.next - 1);
    } else {
        // a printer that flashed or reset the board connects right after: give it the time
        (void)msUntilPrinterListens(3s);
        UC_LOG_I("90_announced_reset: reset cause {}: the tour starts ({} steps), printer {}",
                 cause,
                 steps.size(),
                 std::string_view{AR::printerListening() ? "listening" : "not listening"});
        tour.magic   = Tour::magicValue;
        tour.next    = 0;
        tour.ok      = 0;
        tour.failed  = 0;
        tour.skipped = 0;
        // the request's halves, on the chip (the host test has the edge cases)
        checkEq("request_default", AR::nextRequest(41, 0ms), 42U);
        checkEq("request_stay_away", AR::nextRequest(41, 4s), (40U << 16) | 42U);
    }

    if(tour.next < steps.size()) {
        auto const k = tour.next;
        tour.next    = k + 1;
        setOff(k);
    }
    if(tour.next == steps.size()) {
        tour.next = steps.size() + 1;   // reported once
        UC_LOG_I("ANNOUNCE|DONE|ok={}|failed={}|skipped={}", tour.ok, tour.failed, tour.skipped);
    }

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
