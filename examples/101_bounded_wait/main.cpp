// 101_bounded_wait: bounded register waits (Kvasir::Register::waitUntil, kvasir/Register/Wait.hpp). The image
// injects the Panic policy, so every chip wait of its own boot - the crystal, both PLLs, the resets - already ran
// bounded; then it checks the bounds and policies one by one, and a timeout that panics across a reboot. Judges
// itself: WAIT|DONE|ok=..|fail=..
//
// What it shows
//   - the hook Kvasir::Register::WaitPolicy<Tag::User> = OnTimeout::Panic: one line turns every converted wait of
//     the chip packages into a bounded one; without it they are the `while(!cond) {}` they were, byte for byte
//   - waitUntil<Bound::Polls<N>> / Bound::Microseconds<Us, CpuHz> (a datasheet time as polls at the chip's
//     fastest clock) / Bound::Until<Clock> (a caller's deadline, still ending with interrupts masked)
//   - Kvasir::Register::MicrosecondsBound<Us>: Bound::Microseconds at the hook Register::CpuHzCeiling, which the
//     chip package's chip/WaitBounds.hpp specialises (here from Kvasir::Rp::ChipTraits::cpuHzCeiling)
//   - OnTimeout::Report (the caller gets a WaitResult), Count (counts, carries on), Panic (Cause::timeout with
//     the polled register's address as the detail)
//   - a deterministic timeout on real silicon: the boot holds SPI1 in reset (chip StartUp), so RESET_DONE.spi1
//     never sets
#include <kvasir/Register/Wait.hpp>
#include <kvasir/StartUp/StartUp.hpp>

// before anything instantiates a chip wait
template<>
struct Kvasir::Register::WaitPolicy<Kvasir::Tag::User> {
    using type = Kvasir::Register::OnTimeout::Panic;
};

#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <optional>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// the timeout step's panic: record it, then reboot (80_panic_reboot's handler)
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

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::TimerClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using namespace Kvasir::Register;
// a datasheet bound converts at the chip's ceiling clock
static_assert(std::is_same_v<Kvasir::Register::MicrosecondsBound<500>,
                             Bound::Microseconds<500,
                                                 Kvasir::Rp::ChipTraits::cpuHzCeiling>>);
static_assert(CpuHzCeiling<Kvasir::Tag::User>::value == Kvasir::Rp::ChipTraits::cpuHzCeiling);
using Resets = Kvasir::Peripheral::RESETS::Registers<>;

// RESETS.RESET_DONE's address: the timeout's panic detail
constexpr std::uint32_t resetDoneAddress
  = RegisterTraits<std::remove_cvref_t<decltype(Resets::RESET_DONE::spi1)>>::address;

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xBA17'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED2U;
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  printerWasListening;
    std::uint32_t                  ok;   // the tally, kept across the panic's reboot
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
    UC_LOG_I("WAIT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    auto const last  = Kvasir::Panic::takeLastPanic();
    Kvasir::Boot::logBoot(cause);
    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;

    if(tourBoot) {
        if(tour.printerWasListening == 1U) {
            (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
        }
        // the boot after the Panic step: the record names the timeout and the register
        bool const good = last
                       && last->cause == static_cast<std::uint32_t>(Kvasir::Panic::Cause::timeout)
                       && last->detail == resetDoneAddress;
        UC_LOG_I(
          "WAIT|PANIC|cause={}|detail={:#010x}|expected {:#010x}",
          std::string_view{
            last ? Kvasir::Panic::name(static_cast<Kvasir::Panic::Cause>(last->cause)) : "none"},
          last ? last->detail : 0U,
          resetDoneAddress);
        judge(good, "panic record: cause timeout, detail the register");
        UC_LOG_I("WAIT|DONE|ok={}|fail={}", tour.ok, tour.fail);
    } else {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
        tour.ok   = 0;
        tour.fail = 0;
        UC_LOG_I(
          "101_bounded_wait: the boot's chip waits ran under the Panic policy; reset cause {}",
          cause);

        // 1. already true: one poll
        auto const a
          = waitUntil<Bound::Polls<10>, OnTimeout::Report>(isSet(Resets::RESET_DONE::io_bank0));
        judge(a && a.polls == 1, "already true: 1 poll");

        // 2. never true, a datasheet-style time: 500 us as polls at the chip's ceiling
        auto const t0 = Clock::now();
        auto const b
          = waitUntil<MicrosecondsBound<500>, OnTimeout::Report>(isSet(Resets::RESET_DONE::spi1));
        auto const us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
        UC_LOG_I("WAIT|never true|{} polls|{} (500us at the ceiling clock, x{} margin)",
                 b.polls,
                 us,
                 pollMargin);
        judge(b.timedOut && b.polls == MicrosecondsBound<500>::polls, "never true: polls bound");

        // 3. never true, a deadline on the TIMER, interrupts masked: still ends
        std::chrono::microseconds took{};
        WaitResult                c{};
        {
            Kvasir::Core::IrqGuard const guard{};
            auto const                   start = HW::TimerClock::now();
            c = waitUntil<Bound::Until<HW::TimerClock>, OnTimeout::Report>(
              isSet(Resets::RESET_DONE::spi1),
              Bound::Until<HW::TimerClock>{start + 2ms});
            took = std::chrono::duration_cast<std::chrono::microseconds>(HW::TimerClock::now()
                                                                         - start);
        }
        UC_LOG_I("WAIT|deadline, interrupts masked|{} polls|{}", c.polls, took);
        judge(c.timedOut && took >= 2ms && took < 3ms,
              "never true: TIMER deadline with interrupts masked");

        // 4. Count: counts and carries on
        OnTimeout::Count::timeouts = 0;
        auto const d
          = waitUntil<Bound::Polls<100>, OnTimeout::Count>(isSet(Resets::RESET_DONE::spi1));
        judge(d.timedOut && OnTimeout::Count::timeouts == 1U, "Count policy");

        // 5. the injected policy (Panic) on a wait that never ends: panic, record, reboot
        UC_LOG_I("WAIT|STEP|panic on RESET_DONE.spi1 ({:#010x}), the next boot checks the record",
                 resetDoneAddress);
        auto const until = Clock::now() + 50ms;
        while(Clock::now() < until) {}
        tour.magic               = Tour::magicValue;
        tour.expect              = Tour::expectValue;
        tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
        (void)waitUntil<Bound::Polls<1'000>>(isSet(Resets::RESET_DONE::spi1));
        tour.expect = 0;
        judge(false, "the Panic policy did not panic");
        UC_LOG_I("WAIT|DONE|ok={}|fail={}", tour.ok, tour.fail);
    }

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
