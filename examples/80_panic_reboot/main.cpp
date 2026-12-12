// 80_panic_reboot: every fatal path once, each ending in a reboot, and every next boot saying
// which one it was. A tour across boots: boot k checks the panic boot k-1 recorded against the
// cause it set off, then sets off the next one. The last boot prints the tally.
//
// What it shows
//   - Kvasir::Panic (kvasir/Runtime/Panic.hpp): the one end of every fatal path - assert, abort and
//     exit, a smashed stack, a division by zero, new without a heap, an unhandled interrupt, a
//     fatal sanitizer report, a fault (with Fault::OnFault::Panic) and KVASIR_PANIC - and the
//     application's handler, injected like a critical-section policy: record, then reboot
//   - Panic::record() / takeLastPanic(): the cause and the failing site's address kept in
//     .noInit across the reset, read once at the next boot
//   - Kvasir::Bootrom::reboot(): the restart a product wants instead of a halt on a breakpoint
//   - PM::resetCause(): a tour boot is a watchdog reboot; anything else (a flash, a power-on,
//     a debugger reset) starts the tour over
//   - Panic::FatalStartReaction: what every fatal path does first, before its log line may wait for the
//     printer (LossPolicy::Counted), and again in the dispatch before the handler - outputs off
//     (here the LED); the next boot checks it ran on every path before the handler
//   - exit()'s status as the record's detail, with llvm-libc and with newlib (the step checks it)
//   - the record's time (Port::FreeRunningUs, the chip's TIMER): the next boot checks it lies after the moment the
//     step set its panic off, and less than 2 s after
//   - fmt::assert_fail, the SDK's end of a failed FMT_ASSERT (StartUp/Runtime/PanicEntry.hpp): the cross build's
//     FMT_ASSERT (fmt's internal checks, remote_fmt's) is assert()'s end - its line, then the assertion panic at the
//     calling function's site; in every image whose log brought fmt in
//   - std::terminate, the SDK's in every image (StartUp/Runtime/Cxx.hpp): the abort panic at its caller's site
//
// The handler runs with interrupts masked and maybe with a broken stack: it records and
// reboots, nothing else (no logging, no waiting). Each path logs its own line before it panics.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// A fault goes the way of every other fatal path: Fault::HandlerFor logs the fault frame, then
// its default reaction Fault::OnFault::Panic raises Cause::fault.
using PanicFaultHandler = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.cleanUp = false}>;

namespace {
// how often the fatal start ran in this step, and how often before the handler; .noInit, read at the next boot
struct FatalStarts {
    std::uint32_t total;
    std::uint32_t atHandler;
};

// volatile: written on a fatal path, read back after the reboot
[[gnu::section(".noInit")]] FatalStarts volatile fatalStarts;
}   // namespace

// What every fatal path does first (Panic.hpp): the outputs off - register writes only, any context, again on the
// next fatal path. The LED stands in for them.
struct OutputsOff {
    static void operator()() {
        apply(clear(HW::Pin::led{}));
        fatalStarts.total = fatalStarts.total + 1;
    }
};

template<>
struct Kvasir::Panic::FatalStartReaction<Kvasir::Tag::User> {
    using type = OutputsOff;
};

// The application's end of the line: keep the reason for the next boot, then restart the chip.
struct RebootOnPanic {
    [[noreturn]] static void operator()(Kvasir::Panic::Info const& info) {
        fatalStarts.atHandler = fatalStarts.total;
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
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         PanicFaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using Cause = Kvasir::Panic::Cause;

enum class Trigger : std::uint8_t {
    assertion,
    abort,
    exit,
    stackSmash,
    divideByZero,
    allocation,
    unhandledInterrupt,
    undefinedBehaviour,
    fault,
    user,
    fmtAssert,
    terminate,
};

struct Step {
    Trigger          trigger;
    std::string_view what;
    Cause            expected;
    bool available;   // false: this core or build has no such path (said so, not failed)
    // an aggregate: most Steps leave it out
    std::optional<std::uint32_t> detail{};   // the record's detail, where the path promises one
};

constexpr bool rp2040 = Kvasir::Chip::part == Kvasir::Chip::Part::rp2040;
#ifdef __has_feature
    #if __has_feature(undefined_behavior_sanitizer)
        #define EXAMPLE_HAS_UBSAN 1
    #endif
#endif
#ifdef EXAMPLE_HAS_UBSAN
constexpr bool hasUbsan = true;
#else
constexpr bool hasUbsan = false;
#endif
// FMT_ASSERT and fmt::assert_fail exist where the log brought fmt into this TU (every log variant): not in release
#ifdef FMT_VERSION
constexpr bool hasFmt = true;
#else
constexpr bool hasFmt = false;
#endif

// The RP2040 divides through the SIO divider, whose wrapper calls __aeabi_idiv0 on a zero
// divisor (chip_rp2040 divider.S, PICO_DIVIDER_CALL_IDIV0): divideByZero. The RP2350's Cortex-M33
// divides in hardware, and Kvasir's fault setup sets CCR.DIV_0_TRP (core_cortex_m33 Fault.hpp; reset
// value 0, RP2350 data sheet md l.10209): a UsageFault DIVBYZERO, i.e. the fault path. The UB step
// needs the sanitizer, i.e. the sanitize variant.
constexpr Cause divideByZeroCause = rp2040 ? Cause::divideByZero : Cause::fault;

constexpr std::array steps{
  Step{Trigger::assertion, "assert(false)", Cause::assertion, true},
  Step{Trigger::abort, "std::abort()", Cause::abort, true},
  Step{Trigger::exit, "std::exit(3)", Cause::abort, true, 3U},
  Step{Trigger::stackSmash, "a write past a stack array", Cause::stackSmash, true},
  Step{Trigger::divideByZero, "an int divided by zero", divideByZeroCause, true},
  Step{Trigger::allocation, "operator new without a heap", Cause::allocation, true},
  Step{Trigger::unhandledInterrupt,
       "the I2C1 interrupt, never set up", Cause::unhandledInterrupt,
       true},
  Step{Trigger::undefinedBehaviour,
       "__builtin_unreachable() reached", Cause::undefinedBehaviour,
       hasUbsan},
  Step{Trigger::fault, "an undefined instruction (udf)", Cause::fault, true},
  Step{Trigger::user, "KVASIR_PANIC", Cause::user, true},
  Step{Trigger::fmtAssert, "a failed FMT_ASSERT (fmt::assert_fail)", Cause::assertion, hasFmt},
  Step{Trigger::terminate, "std::terminate()", Cause::abort, true},
};

// The tour's place, kept in .noInit across the reboots it causes.
struct Tour {
    static constexpr std::uint32_t magicValue  = 0x70A5'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED0U;   // a panic of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;   // Expect from the step's start to the next boot
    std::uint32_t                  printerWasListening;   // when the last step set off its panic
    std::uint32_t                  next;                  // the step the next boot sets off
    std::uint32_t                  ok;
    std::uint32_t                  failed;
    std::uint32_t                  skipped;
    std::uint32_t setOffLow;   // the TIMER (Port::FreeRunningUs) right before the step's panic
    std::uint32_t setOffHigh;
};

// the chip's free-running microsecond counter, the one the panic record keeps (RP: the TIMER since its release)
std::uint64_t timerUs() { return Kvasir::Port::FreeRunningUs<Kvasir::Tag::User>{}(); }

// volatile: uninitialised and read back after a reset (LTO would narrow it otherwise)
[[gnu::section(".noInit")]] Tour volatile tour;

// Kept from being folded away: the compiler must not know these are constant.
int volatile zero       = 0;
bool volatile reachable = true;

// A local array the stack protector guards, overrun well past its canary (the frame may keep the
// log's staging bytes between the array and the canary: 64 bytes reach past both).
[[gnu::noinline]] void smashStack() {
    char                 buffer[8];
    char volatile* const p = buffer;
    for(std::size_t i = 0; i != sizeof(buffer) + 64; ++i) { p[i] = 0x5A; }
}

[[gnu::noinline]] void setOff(Trigger       t,
                              std::uint32_t step) {
    switch(t) {
    case Trigger::assertion:  assert(zero != 0 && "on purpose"); break;
    case Trigger::abort:      std::abort();
    case Trigger::exit:       std::exit(3);
    case Trigger::stackSmash: smashStack(); break;
    case Trigger::divideByZero:
        {
            [[maybe_unused]] int const q = 1000 / zero;
            UC_LOG_W("1000 / 0 = {} without a panic", q);
            break;
        }
    case Trigger::allocation:
        {
            void const* const p = ::operator new(16);   // explicit: a new-expression may be elided
            UC_LOG_W("operator new returned {}", reinterpret_cast<std::uintptr_t>(p));
            break;
        }
    case Trigger::unhandledInterrupt:
        apply(Kvasir::Nvic::makeEnable(Kvasir::Interrupt::i2c1),
              Kvasir::Nvic::makeSetPending(Kvasir::Interrupt::i2c1));
        break;
    case Trigger::undefinedBehaviour:
        if(reachable) { __builtin_unreachable(); }
        break;
    case Trigger::fault: asm volatile("udf #0" ::: "memory"); break;
    case Trigger::user:  KVASIR_PANIC("tour step {}: on purpose", step); break;
    case Trigger::fmtAssert:
#ifdef FMT_VERSION
        // the macro fmt's own checks use (to_unsigned of a negative value, a bad width): the cross build defines
        // it to call fmt::assert_fail with the condition's text, live in every variant
        FMT_ASSERT(zero != 0, "on purpose");
#endif
        break;
    case Trigger::terminate: std::terminate();
    }
}

void report() {
    UC_LOG_I("PANIC|DONE|ok={}|failed={}|skipped={}", tour.ok, tour.failed, tour.skipped);
}
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // A copy of the record for the check below, before Boot::logBoot() reports and clears it with
    // the line every firmware that calls it prints: version, reset cause, the fault frame (the
    // fault step), and "the run before this one ended in a panic: <cause>, PC=..., detail ...".
    auto const last = Kvasir::Panic::lastPanic.load();   // a Panic::FullRecord
    Kvasir::Boot::logBoot(cause);

    // A watchdog reset alone does not make a tour boot: REASON is zero only "for the case of a
    // hardware reset" (RP2040 datasheet Table 569), so on the RP2040 a debugger's SYSRESETREQ
    // (every flash) leaves the last watchdog reset's value. The step marks its panic as expected
    // right before it.
    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.next != 0
                       && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    // A printer that heard the last panic's reboot is away for its pause, then reconnects: the
    // next panic must not fall into that reconnect (on the RP2040 the DLL then "rescues" the
    // chip), so wait until it listens again - or ~3 s, if it went for good.
    if(tourBoot && tour.printerWasListening == 1U) {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    }
    if(!tourBoot) {
        UC_LOG_I("80_panic_reboot: reset cause {}: the tour starts ({} steps)",
                 cause,
                 steps.size());
        tour.magic               = Tour::magicValue;
        tour.next                = 0;
        tour.ok                  = 0;
        tour.failed              = 0;
        tour.skipped             = 0;
        tour.printerWasListening = 0;
        // This boot may be one a printer's flash or reset started, and its J-Link is still
        // reconnecting: step 0's reset must not fall into that either. Up to 3 s for it to listen
        // (no printer: the tour starts 3 s later).
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    } else {
        // The boot after step k-1's panic: does the record name the cause it set off?
        auto const& s = steps[tour.next - 1];
        if(!last) {
            tour.failed = tour.failed + 1;
            UC_LOG_E("PANIC|CHECK|{}|{}|none|FAIL (reset cause {})", tour.next - 1, s.what, cause);
        } else {
            auto const got = static_cast<Cause>(last->cause);
            // the outputs went off before the handler ran (twice per path: beginFatal - on the fault path the dump's -
            // and the dispatch)
            bool const started
              = fatalStarts.atHandler >= 1 && fatalStarts.atHandler == fatalStarts.total;
            bool const detailOk = !s.detail || last->detail == *s.detail;
            // the time: after the step set its panic off, within 2 s (the path's log line may wait for the printer)
            auto const setOff
              = (static_cast<std::uint64_t>(tour.setOffHigh) << 32U) | tour.setOffLow;
            auto const time   = last->timeUs();
            bool const timeOk = time > setOff && time - setOff < 2'000'000U;
            bool const ok     = got == s.expected && started && detailOk && timeOk;
            if(ok) {
                tour.ok = tour.ok + 1;
            } else {
                tour.failed = tour.failed + 1;
            }
            UC_LOG_I(
              "PANIC|CHECK|{}|{}|{}|{}|PC={:#010x}|detail={}|count={}|fatal starts={}|time={} us|"
              "{} us after the set-off",
              tour.next - 1,
              s.what,
              std::string_view{Kvasir::Panic::name(got)},
              std::string_view{ok ? "ok" : "FAIL"},
              last->pc,
              last->detail,
              last->count,
              fatalStarts.atHandler,
              time,
              static_cast<std::int64_t>(time - setOff));
        }
    }

    // The steps this core or build has no path for are said and skipped, without a reboot.
    while(tour.next < steps.size() && !steps[tour.next].available) {
        UC_LOG_I("PANIC|SKIP|{}|{}|not on this core or build", tour.next, steps[tour.next].what);
        tour.skipped = tour.skipped + 1;
        tour.next    = tour.next + 1;
    }

    if(tour.next < steps.size()) {
        auto const k = tour.next;
        tour.next    = k + 1;   // before the panic: the next boot checks step k
        UC_LOG_I("PANIC|STEP|{}|{}|expecting {}",
                 k,
                 steps[k].what,
                 std::string_view{Kvasir::Panic::name(steps[k].expected)});
        // the line has to leave before the panic masks the interrupts and reboots
        auto const until = Clock::now() + 50ms;
        while(Clock::now() < until) {}
        tour.expect              = Tour::expectValue;
        tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
        fatalStarts.total        = 0;
        fatalStarts.atHandler    = 0;
        apply(set(HW::Pin::led{}));   // an "output" on: the fatal start turns it off
        auto const now  = timerUs();
        tour.setOffLow  = static_cast<std::uint32_t>(now);
        tour.setOffHigh = static_cast<std::uint32_t>(now >> 32U);
        setOff(steps[k].trigger, k);
        tour.expect = 0;
        // only a path that did not panic gets here
        tour.failed = tour.failed + 1;
        UC_LOG_E("PANIC|CHECK|{}|{}|did not panic|FAIL", k, steps[k].what);
    }

    report();
    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
