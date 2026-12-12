// 225_announced_reset_feed: the watchdog an image binds, fed while an announced reset waits for the log printer
// (Kvasir_SDK Runtime/AnnouncedReset.hpp). A printer that armed the block and then died without ending its session
// (killed, its terminal closed) never acks: the reset's announcement then waits its whole ack bound, ~0.5 s - longer
// than a short watchdog, whose reset would come instead of the one announced. AnnouncedReset::WatchdogFor<Tag::User>
// names the image's watchdog, and every poll of that wait feeds it. A tour over two boots, like 90.
//
// What it shows
//   - the binding, next to the watchdog's alias: `template<> struct Kvasir::AnnouncedReset::WatchdogFor<
//     Kvasir::Tag::User> { using type = ::Watchdog; };` - announce() and announceVia() find it where they are
//     instantiated (Port::LateT), Health::WatchdogFront's feed(AnnouncedResetKey) feeds it
//   - step 0, fed: a 200 ms watchdog armed, then the announcement on this example's own block, armed as a printer
//     arms it and never acked (announceVia() with the chip's microsecond counter, as announce() waits): it times out
//     after more than twice the watchdog's timeout, and the chip runs on
//   - step 1, not fed: the same wait with a Feed that does nothing, as an image without the binding waits: the
//     watchdog resets the chip in the middle of it, and the next boot's reset cause is the watchdog's timeout. The
//     printer is asked to stay away first (announce(1000)), as before every reset of the chip's own (90)
//
// Judges itself: WDFEED|DONE|ok=..|failed=..
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::TimerClock;   // the TIMER: it counts on while the wait masks interrupts

struct WatchdogConfig {
    static constexpr auto clockSpeed   = HW::crystalSpeed;   // clk_ref, which the tick divides
    static constexpr auto overrunTime  = std::chrono::milliseconds{200};
    static constexpr bool pauseOnDebug = false;   // the printer's RTT reads must not pause it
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
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
namespace AR = Kvasir::AnnouncedReset;

// the block as a printer leaves it that armed it and died: the magic, armed, and no ack ever
AR::Block volatile silentPrinter{AR::magicValue, AR::hostArmed, 0, 0};

// the wait as an image without the binding has it
struct NoFeed {
    static void feed() {}
};

struct Tour {
    static constexpr std::uint32_t magicValue = 0x5D0F'EED5U;
    static constexpr std::uint32_t expectValue
      = 0xB17E'0225U;   // step 1's watchdog reset is under way
    std::uint32_t magic;
    std::uint32_t expect;
    std::uint32_t ok;
    std::uint32_t failed;
};

// volatile: uninitialised and read back after the reset (LTO would narrow it otherwise)
[[gnu::section(".noInit")]] Tour volatile tour;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.failed = tour.failed + 1;
    }
    UC_LOG_I("WDFEED|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// the announcement on the silent block as announce() waits, the ack bound timed by the chip's microsecond counter;
// announceVia's Feed by default the bound watchdog's (WatchdogFor above)
AR::Outcome waitForSilentPrinter() {
    return AR::announceVia(AR::VolatileAccess{silentPrinter},
                           true,
                           AR::defaultPolls(),
                           0,
                           &kvasir_announced_reset_time_us);
}

AR::Outcome waitForSilentPrinterUnfed() {
    return AR::announceVia<AR::VolatileAccess, NoFeed>(AR::VolatileAccess{silentPrinter},
                                                       true,
                                                       AR::defaultPolls(),
                                                       0,
                                                       &kvasir_announced_reset_time_us);
}

void fed() {
    UC_LOG_I("WDFEED|STEP|0|fed|a {} watchdog, a printer that armed the block and never answers",
             WatchdogConfig::overrunTime);
    Watchdog::arm();
    Watchdog::feed();
    auto const start   = Clock::now();
    auto const outcome = waitForSilentPrinter();
    auto const waited = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
    Watchdog::disarm();
    UC_LOG_I("WDFEED|WAIT|{}|the watchdog's timeout {}", waited, WatchdogConfig::overrunTime);
    judge(outcome == AR::Outcome::timedOut, "timed_out: no ack from a printer that died");
    judge(waited > 2 * WatchdogConfig::overrunTime && waited < 2s,
          "the wait outlasted the watchdog twice over, and the chip ran on");
}

// returns only when the watchdog did not bite
void notFed() {
    UC_LOG_I(
      "WDFEED|STEP|1|not_fed|the same wait unfed: the watchdog's reset comes in the middle of it");
    {
        auto const until = Clock::now() + 50ms;   // the line has to leave first
        while(Clock::now() < until) {}
    }
    tour.expect = Tour::expectValue;
    // the printer stays off the chip through the reset that comes: the 200 ms and the boot after them
    static_cast<void>(AR::announce(1'000));
    Watchdog::arm();
    Watchdog::feed();
    static_cast<void>(waitForSilentPrinterUnfed());
    Watchdog::disarm();
    tour.expect = 0;
    judge(false, "the watchdog reset the chip in the unfed wait");
    UC_LOG_I("WDFEED|DONE|ok={}|failed={}", tour.ok, tour.failed);
}
}   // namespace

int main() {
    Watchdog::disarm();   // a timeout's watchdog stays ENABLED across the reset (89_watchdog_check)
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // REASON alone does not make a tour boot (a flash leaves it on the RP2040): the marker does
    bool const watchdogCause = cause == Kvasir::PM::ResetCause::watchdogTimer
                            || cause == Kvasir::PM::ResetCause::watchdogForce;
    bool const ours
      = watchdogCause && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect = 0;
    // a printer that flashed or reset the board, or that was asked to stay away, connects right after: wait for it
    static_cast<void>(AR::waitForPrinter(3'000'000));

    if(ours) {
        UC_LOG_I("WDFEED|JUDGE|1|not_fed");
        judge(cause == Kvasir::PM::ResetCause::watchdogTimer,
              "reset_cause: the watchdog's timeout, in the unfed wait");
        UC_LOG_I("WDFEED|DONE|ok={}|failed={}", tour.ok, tour.failed);
    } else {
        UC_LOG_I("225_announced_reset_feed: reset cause {}: the tour starts, printer {}",
                 cause,
                 std::string_view{AR::printerListening() ? "listening" : "not listening"});
        tour.magic  = Tour::magicValue;
        tour.ok     = 0;
        tour.failed = 0;
        fed();
        notFed();
    }

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
