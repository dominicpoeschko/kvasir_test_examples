// 159_stack_protector: the stack guard at the bottom of core 0's stack. Kvasir::StackProtector puts a 32-byte sentinel
// there and checks it every main-loop turn; an overwritten sentinel is a panic of its own cause,
// Panic::Cause::stackOverflow, with no program site and the overwritten words as its detail. A tour across the
// reboots the default fatal end makes: boot 1 overwrites the highest sentinel word (the one a growing stack reaches
// first), boot 2 four words, boot 3 recurses deep into the stack but stops above the guard (no panic), and checks the
// records of the two before.
//
// What it shows
//   - Kvasir::StackProtector (Runtime/StackProtector.hpp): the sentinel, turn() in the main loop, the panic
//     "stack overflow: N of 8 StackProtector sentinel words at the stack bottom overwritten" - not an assert, so it
//     does not depend on NDEBUG
//   - the record: cause stack overflow, PC 0 ("no program site": the check finds the damage a turn later), detail =
//     the words overwritten - against __stack_chk_fail's "stack smash" with its caller's PC (80_panic_reboot step 3)
//   - a deep but intact stack: the guard does not fire
//   - the boot report names it at the next boot
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using Cause = Kvasir::Panic::Cause;

struct Step {
    std::string_view what;
    std::uint32_t words;   // sentinel words to overwrite; 0: the deep recursion, no panic expected
};

constexpr std::array steps{
  Step{      "the highest sentinel word overwritten", 1},
  Step{            "four sentinel words overwritten", 4},
  Step{"a deep recursion that stops above the guard", 0},
};

// The tour's place, kept in .noInit across the reboots it causes (80_panic_reboot's shape).
struct Tour {
    static constexpr std::uint32_t magicValue  = 0x57AC'C0DEU;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED3U;   // a panic of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  next;
    std::uint32_t                  ok;
    std::uint32_t                  failed;
};

[[gnu::section(".noInit")]] Tour volatile tour;

// The sentinel lies at the stack's lowest address; the stack grows down onto it, so the highest word goes first.
void overwrite(std::uint32_t words) {
    auto& s = StackProtector::sentinel;
    for(std::uint32_t i = 0; i != words; ++i) { s[s.size() - 1 - i] = 0x5A5A'5A5AU; }
}

// The lowest stack pointer the recursion reached, as the distance to the sentinel's top.
std::uint32_t volatile lowestAbove = 0xFFFF'FFFFU;

// Frames of a few hundred bytes down to 512 bytes above the guard, then back up.
[[gnu::noinline]] std::uint32_t grow(std::uint32_t depth) {
    std::array<std::uint8_t, 128> frame{};
    std::uint8_t volatile* const  p = frame.data();
    for(std::size_t i = 0; i != frame.size(); ++i) { p[i] = static_cast<std::uint8_t>(depth + i); }
    auto const sp  = Kvasir::Panic::stackPointer();
    auto const top = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(
      StackProtector::sentinel.data() + StackProtector::sentinel.size()));
    // NOLINTNEXTLINE(readability-use-std-min-max) // a volatile: stored only when lower
    if(sp - top < lowestAbove) { lowestAbove = sp - top; }
    if(sp > top + 512U) { return grow(depth + 1) + p[depth % frame.size()]; }
    return p[0];
}
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    auto const last  = Kvasir::Panic::lastPanic.load();   // a Panic::FullRecord
    // the boot report: "the run before this one ended in a panic: stack overflow, PC=0x00000000, detail N"
    Kvasir::Boot::logBoot(cause);

    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.next != 0
                       && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    if(!tourBoot) {
        UC_LOG_I("159_stack_protector: reset cause {}: the tour starts ({} steps)",
                 cause,
                 steps.size());
        tour.magic  = Tour::magicValue;
        tour.next   = 0;
        tour.ok     = 0;
        tour.failed = 0;
        // a printer's flash or reset may still be reconnecting: the first reboot must not fall into that
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    } else {
        auto const& s  = steps[tour.next - 1];
        bool const  ok = last && static_cast<Cause>(last->cause) == Cause::stackOverflow
                      && last->pc == 0U && last->detail == s.words;
        if(ok) {
            tour.ok = tour.ok + 1;
        } else {
            tour.failed = tour.failed + 1;
        }
        UC_LOG_I(
          "STACKGUARD|CHECK|{}|{}|{}|PC={:#010x}|detail={}|{}",
          tour.next - 1,
          s.what,
          std::string_view{last ? Kvasir::Panic::name(static_cast<Cause>(last->cause)) : "none"},
          last ? last->pc : 0U,
          last ? last->detail : 0U,
          std::string_view{ok ? "ok" : "FAIL"});
    }

    // no runChipEntries in this loop: its StackProtector::turn() calls are the steps' checks, not a loop pass
    while(tour.next < steps.size()) {
        auto const  k = tour.next;
        auto const& s = steps[k];
        tour.next     = k + 1;
        UC_LOG_I("STACKGUARD|STEP|{}|{}", k, s.what);
        if(s.words != 0) {
            auto const until = Clock::now() + 50ms;   // the line has to leave before the panic
            while(Clock::now() < until) {}
            tour.expect = Tour::expectValue;
            overwrite(s.words);
            StackProtector::turn();   // the main loop's check, here at once
            tour.expect = 0;
            tour.failed = tour.failed + 1;
            UC_LOG_E("STACKGUARD|CHECK|{}|{}|did not panic|FAIL", k, s.what);
        } else {
            auto const r = grow(0);
            StackProtector::turn();
            bool const ok = lowestAbove <= 512U + 256U;   // it really went deep
            if(ok) {
                tour.ok = tour.ok + 1;
            } else {
                tour.failed = tour.failed + 1;
            }
            UC_LOG_I(
              "STACKGUARD|CHECK|{}|{}|no panic, {} bytes above the guard at the deepest ({})|{}",
              k,
              s.what,
              lowestAbove,
              r,
              std::string_view{ok ? "ok" : "FAIL"});
        }
    }

    HW::Every<Clock> say{2s};
    HW::Every<Clock> blink{500ms};
    while(true) {
        if(say.due()) { UC_LOG_I("STACKGUARD|DONE|ok={}|failed={}", tour.ok, tour.failed); }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
