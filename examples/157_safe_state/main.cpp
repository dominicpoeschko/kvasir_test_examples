// 157_safe_state: one safe state for every fatal path. The image's outputs - the LED, a PWM output and an entry on core
// 1 - list what "off" means as Hook::SafeState entries; one line names Startup::SafeStateOf<Startup> as the image's
// Panic::FatalStartReaction, and every fatal path runs it before its log line, again with interrupts masked before the
// handler, and as the fault handler's default clean-up. A tour across reboots: each boot checks how often the entries
// of both cores ran on the path the boot before set off, and what the PWM output was left at, then sets off the next
// path. The panics end in the default handler: record, then the chip's reboot.
//
// What it shows
//   - Kvasir::Startup::SafeStateOf<S> (kvasir/StartUp/SafeState.hpp): every Extend<Hook::SafeState, &f> of both
//     cores' lists (core 1's SecondaryCore list too), in list order, in one out-of-line function, without the hook
//     profiler
// - the late hook Kvasir::Panic::FatalStartReaction<Kvasir::Tag::User> naming it, after `using Startup`; Start<S>
// refuses a list with SafeState entries and no such line (the compile error says what to add)
//   - how often it runs: twice on a logged path (beginFatal, then the dispatch), once on a log-less raise (the
//     dispatch), three times on a fault with a log (the fault handler's clean-up Options::cleanUp, the dump's
//     beginFatal, the dispatch of the panic Fault::OnFault::Panic raises), twice on a fault without one
//   - chip_rp_common PWM's opt-in `safeDuty`: the driver's own SafeState entry writes the compare value; the next
//     entry reads it back
//   - a panic on core 1 runs core 0's entries as well
//   - Kvasir::Port::StopOtherCore (chip_rp_common StopOtherCore.hpp) right after the safe state, so the other core
//     cannot turn an output on again: a panic on core 0 resets core 1 into the boot ROM, a panic on core 1 parks core
//     0 in its NMI (an IO_QSPI interrupt core 1 forces, routed to core 0's NMI; Multicore::Core0Park). The next boot
//     counts the other core's loop turns after the last start (a handful)
//   - the default fatal end (Runtime/Panic.hpp): no handler of the image's own, every panic reboots the chip
//
// Not shown: a panic before the peripherals' init (the safe state then finds the PWM still in reset and skips it,
// RESETS.RESET_DONE): nothing in an image can set one off that early without a test hook in the start code.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <atomic>
#include <chip/rp_common/pwm.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/StartUp/SafeState.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

// TIMER0: one counter for the chip, readable from both cores (HWConfigCommon.hpp)
using Clock = HW::TimerClock;

namespace {
// What the entries saw on the last fatal path, read by the next boot. volatile, in .noInit: written on a fatal
// path, read back after the reboot.
struct Seen {
    std::uint32_t core0;   // core 0's entry (Outputs) ran
    std::uint32_t core1;   // core 1's entry (Core1Outputs) ran
    std::uint32_t cc;   // the PWM output's compare value after the driver's entry, read by Observer
    std::uint32_t otherAtStart;   // the other core's loop count when the last start ran (Outputs)
};

[[gnu::section(".noInit")]] Seen volatile seen;

// Each core's busy loop counts its turns here: how far the other core got after the safe state (Port::StopOtherCore).
struct Loops {
    std::uint32_t core0;
    std::uint32_t core1;
};

[[gnu::section(".noInit")]] Loops volatile loops;

// a stopped core makes a handful of turns between the start and the stop, a running one millions
constexpr std::uint32_t stoppedTurns = 1'000;
}   // namespace

namespace HW {
// The PWM output: 10 kHz on the board's pwm_out pin, off (compare 0) on a fatal path.
struct OutPwmConfig {
    static constexpr auto clockSpeed = clockSpeedValue;
    static constexpr auto frequency  = 10'000;
    static constexpr auto safeDuty   = 0;
};
}   // namespace HW

using OutPwm = Kvasir::PWM::PWM<HW::Pin::pwm_out, HW::OutPwmConfig>;

// Core 0's outputs: the LED off. Register writes only - this runs in any context, on either core.
struct Outputs {
    static void safeState() {
        apply(clear(HW::Pin::led{}));
        seen.core0        = seen.core0 + 1;
        seen.otherAtStart = Kvasir::Sio::cpuId() == 0U ? loops.core1 : loops.core0;
    }

    using Extends = Kvasir::Startup::Extend<Kvasir::Hook::SafeState, &safeState>;
};

// After the PWM's entry in list order: what it left in the compare register.
struct Observer {
    static void safeState() {
        if constexpr(OutPwm::channelA) {
            seen.cc = static_cast<std::uint32_t>(get<0>(apply(read(OutPwm::Regs::CC::a))));
        } else {
            seen.cc = static_cast<std::uint32_t>(get<0>(apply(read(OutPwm::Regs::CC::b))));
        }
    }

    using Extends = Kvasir::Startup::Extend<Kvasir::Hook::SafeState, &safeState>;
};

// Core 1's part: an entry in core 1's list. SafeStateOf runs it whichever core panics.
struct Core1Outputs {
    static void safeState() { seen.core1 = seen.core1 + 1; }

    using Extends = Kvasir::Startup::Extend<Kvasir::Hook::SafeState, &safeState>;
};

// Core 1's faults on core 1's stack, with the default clean-up (the image's fatal start) and the panic path.
using Core1FaultHandler = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048},
                                                    Kvasir::Startup::Core1StackTop>;

[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main();

using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, 2000>,
                                             Core1FaultHandler,
                                             Core1Outputs>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Outputs,
                                         OutPwm,
                                         Observer,
                                         Core1>;

// The one line: the image's safe state is its fatal start. Before `template struct Start<Startup>` (which checks it).
template<>
struct Kvasir::Panic::FatalStartReaction<Kvasir::Tag::User> {
    using type = Kvasir::Startup::SafeStateOf<::Startup>;
};

namespace {
using Cause = Kvasir::Panic::Cause;

enum class Trigger : std::uint8_t { logged, logless, fault, core1 };

#ifdef USE_UC_LOG
constexpr std::uint32_t faultStarts = 3;   // clean-up, the dump's beginFatal, the dispatch
#else
constexpr std::uint32_t faultStarts = 2;   // clean-up, the dispatch
#endif

struct Step {
    Trigger          trigger;
    std::string_view what;
    Cause            expected;
    std::uint32_t    starts;   // how often each entry runs on this path
};

constexpr std::array steps{
  Step{ Trigger::logged,                   "KVASIR_PANIC on core 0",  Cause::user,           2},
  Step{Trigger::logless,              "Panic::raise(user), no line",  Cause::user,           1},
  Step{  Trigger::fault, "an undefined instruction (udf) on core 0", Cause::fault, faultStarts},
  Step{  Trigger::core1,                   "KVASIR_PANIC on core 1",  Cause::user,           2},
};

// The tour's place, kept in .noInit across the reboots it causes (80_panic_reboot's shape).
struct Tour {
    static constexpr std::uint32_t magicValue  = 0x5AFE'57A7U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED1U;   // a panic of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  next;   // the step the next boot sets off
    std::uint32_t                  ok;
    std::uint32_t                  failed;
};

[[gnu::section(".noInit")]] Tour volatile tour;

// core 0 asks core 1 to panic
[[KVASIR_CORE0_BSS]] std::atomic<std::uint32_t> core1Request{0};
// core 1 counts its turns only while a step runs: the next boot launches core 1 again before main() checks
[[KVASIR_CORE0_BSS]] std::atomic<bool> counting{false};

void setOff(Trigger       t,
            std::uint32_t k) {
    switch(t) {
    case Trigger::logged:  KVASIR_PANIC("157 step {}: on purpose", k); break;
    case Trigger::logless: Kvasir::Panic::raise(Cause::user);
    case Trigger::fault:   asm volatile("udf #0" ::: "memory"); break;
    case Trigger::core1:
        {
            // core 1's end takes a while: its log line, the drain, the printer's ack of the announced reset
            core1Request.store(k + 1, std::memory_order_release);
            auto const until = Clock::now() + 5s;
            while(Clock::now() < until) { loops.core0 = loops.core0 + 1; }
            break;
        }
    }
}
}   // namespace

[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main() {
    while(true) {
        if(counting.load(std::memory_order_relaxed)) { loops.core1 = loops.core1 + 1; }
        if(auto const r = core1Request.load(std::memory_order_acquire); r != 0) {
            KVASIR_PANIC("157 step {} on core 1: on purpose", r - 1);
        }
    }
}

int main() {
    HW::logBoardBanner();
    auto const cause  = Kvasir::PM::resetCause();
    auto const record = Kvasir::Panic::lastPanic.load();
    auto const last   = record ? std::optional<std::uint32_t>{record->cause} : std::nullopt;
    Kvasir::Boot::logBoot(cause);

    // the default end reboots through the boot ROM: the boot after it reads a watchdog reset (80_panic_reboot)
    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.next != 0
                       && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    if(!tourBoot) {
        UC_LOG_I("157_safe_state: reset cause {}: the tour starts ({} steps)", cause, steps.size());
        tour.magic  = Tour::magicValue;
        tour.next   = 0;
        tour.ok     = 0;
        tour.failed = 0;
        // a printer's flash or reset may still be reconnecting: the first reboot must not fall into that
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    } else {
        auto const& s = steps[tour.next - 1];
        // how many turns the other core made after the last start: core 1 after a panic on core 0, and the reverse
        bool const          onCore1 = s.trigger == Trigger::core1;
        std::uint32_t const after   = (onCore1 ? loops.core0 : loops.core1) - seen.otherAtStart;
        bool const ok = last && static_cast<Cause>(*last) == s.expected && seen.core0 == s.starts
                     && seen.core1 == s.starts
                     && seen.cc == std::uint32_t{HW::OutPwmConfig::safeDuty}
                     && after < stoppedTurns;
        if(ok) {
            tour.ok = tour.ok + 1;
        } else {
            tour.failed = tour.failed + 1;
        }
        UC_LOG_I(
          "SAFE|CHECK|{}|{}|cause={}|core0 starts={}|core1 starts={}|expected {}|pwm cc={}|other "
          "core {}: {} "
          "turns after the safe state|{}",
          tour.next - 1,
          s.what,
          std::string_view{last ? Kvasir::Panic::name(static_cast<Cause>(*last)) : "none"},
          seen.core0,
          seen.core1,
          s.starts,
          seen.cc,
          std::string_view{onCore1 ? "0 (parked)" : "1 (reset)"},
          after,
          std::string_view{ok ? "ok" : "FAIL"});
    }

    if(tour.next < steps.size()) {
        auto const k = tour.next;
        tour.next    = k + 1;
        UC_LOG_I("SAFE|STEP|{}|{}", k, steps[k].what);
        auto const until = Clock::now() + 50ms;   // the line has to leave before the panic
        while(Clock::now() < until) {}
        seen.core0  = 0;
        seen.core1  = 0;
        seen.cc     = 0xFFFF'FFFFU;
        loops.core0 = 0;
        loops.core1 = 0;
        counting.store(true, std::memory_order_relaxed);
        apply(set(HW::Pin::led{}));   // the outputs on
        OutPwm::setDuty(OutPwm::initialTop / 2);
        tour.expect = Tour::expectValue;
        setOff(steps[k].trigger, k);
        tour.expect = 0;
        tour.failed = tour.failed + 1;
        UC_LOG_E("SAFE|CHECK|{}|{}|did not panic|FAIL", k, steps[k].what);
    }

    HW::Every<Clock> report{2s};
    HW::Every<Clock> blink{500ms};
    while(true) {
        if(report.due()) { UC_LOG_I("SAFE|DONE|ok={}|failed={}", tour.ok, tour.failed); }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
