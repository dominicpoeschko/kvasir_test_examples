// 136_fault_unreadable_frame: the fault record (Kvasir::Fault::lastFault, CRC-checked, every image's) when the
// faulting context's stack pointer is wild. A tour like 96_fault_records': each boot checks what the
// previous boot's fault left behind, then sets off the next fault; the fault handler's action reboots. The last boot
// prints the tally: BADFRAME|DONE|ok=..|failed=..|skipped=..
//
// What it shows
//   - a fault whose exception frame cannot be read (PSP at 0x30000020, where no bus slave answers): the handler does
//     not read it - reading it would fault again inside the handler, a lockup on the M0+ - but writes the record
//     without the frame (flag frameValid clear, the frame's registers 0) and with the real EXC_RETURN, r4-r11 and
//     fault status registers, logs nothing (the record reports at the next boot), and runs its fault action (here:
//     a reboot)
//   - a stacking error (M33: CFSR STKOF after a stack overflow) counts as "no frame" too
//   - control steps: a fault with a readable frame still records it, on MSP, and - in the _scratch variant on the
//     RP2040 - on core 1's stack in the SRAM4 scratch bank, which lies outside the linker's `ram` region
//   - the boot report (Kvasir::Boot::takePrevious / logBoot) on every boot
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>
#ifdef KVASIR_MULTICORE
    #include <kvasir/StartUp/SecondaryCore.hpp>
#endif

using namespace std::chrono_literals;

#ifdef KVASIR_MULTICORE
// TIMER0: SysTick is per core (HWConfigCommon.hpp)
using Clock = HW::TimerClock;
#else
using Clock = HW::SystickClock;
#endif

// The fault's last act: reboot, so the next boot reads the record.
struct RebootAction {
    [[noreturn]] void operator()() { Kvasir::Bootrom::reboot(); }
};

// every fault handler of the image ends in it (the hook FaultReaction); no clean-up besides the record
template<>
struct Kvasir::Fault::FaultReaction<Kvasir::Tag::User> {
    using type = RebootAction;
};

using RebootingFaultHandler = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.cleanUp = false}>;

#ifdef KVASIR_MULTICORE
[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main();

// core 1's handler on core 1's own stack (in the scratch variant: SRAM4, outside `ram`)
using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 1024, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

using Core1 = Kvasir::Startup::
  SecondaryCore<&core1Main, Kvasir::Startup::LaunchTimeout<Clock, 2000>, Core1FaultHandler>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         RebootingFaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Core1>;
#else
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         RebootingFaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;
#endif

namespace {
constexpr bool m33 = Kvasir::Chip::part != Kvasir::Chip::Part::rp2040;
#ifdef KVASIR_MULTICORE
constexpr bool core1Step = true;
#else
constexpr bool core1Step = false;
#endif

enum class Trigger : std::uint8_t { badPsp, udf, stackOverflow, core1Udf };

struct Step {
    Trigger          trigger;
    std::string_view what;
    bool             frame;       // whether the record must hold the stacked frame
    bool             psp;         // EXC_RETURN bit 2: the frame was on PSP
    bool             available;   // false: not on this core / in this variant (said so, not failed)
};

constexpr std::array steps{
  Step{       Trigger::badPsp,      "udf with PSP at 0x30000020", false,  true,      true},
  Step{          Trigger::udf,            "udf on MSP (control)",  true, false,      true},
  // the M0+ has no stack limit: an overflow runs off the bottom of RAM while stacking and locks the core up before
  // any handler runs (96_fault_records' README)
  Step{Trigger::stackOverflow,          "stack overflow (STKOF)", false, false,       m33},
  // _scratch variant only
  Step{     Trigger::core1Udf, "udf on core 1's stack (control)",  true, false, core1Step},
};

// what r0-r3 hold when a udf step faults: the record's r0..r3 must be these
constexpr std::array<std::uint32_t, 4> markers{0x1360'0000U,
                                               0x1360'1111U,
                                               0x1360'2222U,
                                               0x1360'3333U};

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xBADF'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED2U;   // a fault of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  printerWasListening;
    std::uint32_t                  next;
    std::uint32_t                  ok;
    std::uint32_t                  failed;
    std::uint32_t                  skipped;
};

[[gnu::section(".noInit")]] Tour volatile tour;

#define EXAMPLE136_MARKERS     \
    "ldr r0, =0x13600000   \n" \
    "ldr r1, =0x13601111   \n" \
    "ldr r2, =0x13602222   \n" \
    "ldr r3, =0x13603333   \n"

// Deep enough to run past MSPLIM; the limit is never reached (the compiler does not know that).
std::uint32_t volatile recursionLimit = 0xFFFF'FFFFU;

[[gnu::noinline]] std::uint32_t recurse(std::uint32_t depth) {
    std::uint32_t volatile local[64]{};
    local[depth % 64] = depth;
    if(depth == recursionLimit) { return 0; }
    return recurse(depth + 1) + local[(depth + 1) % 64];
}

#ifdef KVASIR_MULTICORE
std::atomic<std::uint32_t> core1Go{0};
constexpr std::uint32_t    Go = 0x6060'6060U;
#endif

[[gnu::noinline]] void setOff(Trigger t) {
    switch(t) {
    case Trigger::badPsp:
        // PSP to an address no bus slave decodes (bits 31:28 = 3; RP2040 datasheet 2.2, RP2350 datasheet 2.2:
        // "Unmapped address ranges raise a bus error"), thread mode onto PSP (CONTROL.SPSEL, Armv6-M ARM DDI0419E
        // B1.4.4), then fault - all in one block, so no compiled push runs on the bad stack. Exception entry
        // stacks to 0x30000000 and fails; the handler is still entered (a derived HardFault/BusFault, DDI0419E
        // B1.5.11) with PSP there.
        asm volatile(
          ".syntax unified       \n"
          "ldr r0, =0x30000020   \n"
          "msr psp, r0           \n"
          "mrs r0, control       \n"
          "movs r1, #2           \n"
          "orrs r0, r1           \n"
          "msr control, r0       \n"
          "isb                   \n" EXAMPLE136_MARKERS
          "udf #1                \n"
          "b 1f                  \n"
          ".ltorg                \n"
          "1:                    \n" ::
            : "r0", "r1", "r2", "r3", "memory");
        break;
    case Trigger::udf:
        asm volatile(EXAMPLE136_MARKERS "udf #1 \n b 1f \n .ltorg \n 1: \n" ::
                       : "r0", "r1", "r2", "r3", "memory");
        break;
    case Trigger::stackOverflow: (void)recurse(0); break;
    case Trigger::core1Udf:
#ifdef KVASIR_MULTICORE
        core1Go.store(Go);
        {
            // core 1's handler reboots the chip long before this
            auto const until = Clock::now() + 1s;
            while(Clock::now() < until) {}
        }
#endif
        break;
    }
}

bool expect(bool             good,
            std::string_view what) {
    if(!good) { UC_LOG_E("BADFRAME|FAIL|{}", what); }
    return good;
}

// The record against the step that set it off.
bool check(Step const&                   s,
           std::uint32_t                 index,
           Kvasir::Boot::Previous const& previous) {
    if(!previous.fault) {
        UC_LOG_E("BADFRAME|CHECK|{}|{}|no fault record|FAIL", index, s.what);
        return false;
    }
    auto const& f    = *previous.fault;
    bool        good = true;
    good             = expect(f.count == 1, "count") && good;
    good             = expect(((f.flags & Kvasir::Fault::FullRecord::frameValid) != 0) == s.frame,
                              "the record's frameValid flag")
                    && good;
    good = expect(((f.excReturn & (1U << 2)) != 0) == s.psp, "EXC_RETURN stack (bit 2)") && good;
    if(s.frame) {
        good = expect(f.pc != 0, "pc from the frame") && good;
        good = expect(f.r0 == markers[0] && f.r1 == markers[1] && f.r2 == markers[2]
                        && f.r3 == markers[3],
                      "r0..r3 markers")
            && good;
    } else {
        good = expect(f.pc == 0 && f.lr == 0 && f.xpsr == 0 && f.r0 == 0 && f.r1 == 0 && f.r2 == 0
                        && f.r3 == 0 && f.r12 == 0,
                      "zero registers: no frame")
            && good;
    }
    UC_LOG_I("BADFRAME|CHECK|{}|{}|{}|pc={:#010x}|r0={:#010x}|exc_return={:#010x}",
             index,
             s.what,
             std::string_view{good ? "ok" : "FAIL"},
             f.pc,
             f.r0,
             f.excReturn);
    return good;
}
}   // namespace

#ifdef KVASIR_MULTICORE
[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main() {
    while(core1Go.load() != Go) {}
    asm volatile(EXAMPLE136_MARKERS "udf #2 \n b 1f \n .ltorg \n 1: \n" ::
                   : "r0", "r1", "r2", "r3", "memory");
    while(true) { asm volatile("wfe"); }
}
#endif

int main() {
    HW::logBoardBanner();
    auto const cause    = Kvasir::PM::resetCause();
    auto const previous = Kvasir::Boot::takePrevious();
    Kvasir::Boot::logBoot(cause, previous);

    // a tour boot: a watchdog reboot after a fault of ours (80_panic_reboot's rule)
    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.next != 0
                       && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    if(tourBoot && tour.printerWasListening == 1U) {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    }
    if(!tourBoot) {
        UC_LOG_I("136_fault_unreadable_frame: reset cause {}: the tour starts ({} steps)",
                 cause,
                 steps.size());
        tour.magic               = Tour::magicValue;
        tour.next                = 0;
        tour.ok                  = 0;
        tour.failed              = 0;
        tour.skipped             = 0;
        tour.printerWasListening = 0;
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    } else {
        auto const k = tour.next - 1;
        if(check(steps[k], k, previous)) {
            tour.ok = tour.ok + 1;
        } else {
            tour.failed = tour.failed + 1;
        }
    }

    while(tour.next < steps.size() && !steps[tour.next].available) {
        UC_LOG_I("BADFRAME|SKIP|{}|{}|not on this core", tour.next, steps[tour.next].what);
        tour.skipped = tour.skipped + 1;
        tour.next    = tour.next + 1;
    }

    if(tour.next < steps.size()) {
        auto const k = tour.next;
        tour.next    = k + 1;
        UC_LOG_I("BADFRAME|STEP|{}|{}", k, steps[k].what);
        auto const until = Clock::now() + 50ms;   // the line has to leave before the fault reboots
        while(Clock::now() < until) {}
        tour.expect              = Tour::expectValue;
        tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
        setOff(steps[k].trigger);
        tour.expect = 0;
        tour.failed = tour.failed + 1;
        UC_LOG_E("BADFRAME|CHECK|{}|{}|did not fault|FAIL", k, steps[k].what);
    }

    UC_LOG_I("BADFRAME|DONE|ok={}|failed={}|skipped={}", tour.ok, tour.failed, tour.skipped);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
