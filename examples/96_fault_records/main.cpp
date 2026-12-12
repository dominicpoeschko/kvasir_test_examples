// 96_fault_records: the full fault record (Kvasir::CrashRecord::Full) across reboots. A tour like
// 80_panic_reboot's: each boot checks what the previous boot's fault left behind, then sets off the
// next fault. The last boot prints the tally: FAULTREC|DONE|ok=..|failed=..
//
// What it shows
//   - the hook Kvasir::CrashRecord::RecordFormat = Full<{.stackBytes = 256}>: one line chooses the options
//     of the CRC-checked records every image keeps (kvasir/Runtime/CrashRecord.hpp); without it Full<>, no
//     stack copy
//   - Kvasir::Boot::takePrevious(): the fault record taken once - the stacked frame, r4-r11 at the
//     handler's entry, MSP/PSP/CONTROL, MSPLIM/PSPLIM on the M33, CFSR/HFSR/MMFAR/BFAR/SHCSR/ICSR,
//     which core, the faulting SP, a 256-byte copy of the faulting stack (Fault::lastStack) - and the
//     boot report printing it through the record formatters Fault::logFault / Panic::logPanic
//     (kvasir/Runtime/CrashLog.hpp), the lines Boot::logBoot(cause, previous) prints
//   - the record is written before the clean-up action runs, and in images without uc_log too
//   - Kvasir::Persistent<T, Tag> (kvasir/Util/Persistent.hpp), what the records are made of: a value
//     in .noInit that one flipped bit turns into "nothing" - the bit flipped by its test hook
//     Kvasir::Test::corruptStoredRecord(record, bit)
//
// Each step loads marker values into r4-r11 in the same asm block that faults, so the record's
// r4..r11 must hold them. Per step: M33 UNDEFINSTR, PRECISERR + BFARVALID with BFAR, UNALIGNED, STKOF
// (frame lost, MSP at or less than one recursion frame above MSPLIM), STKERR for a fault on a PSP where no
// bus slave is (no frame: the record keeps r4-r11, EXC_RETURN and PSP, the stack snapshot is empty); M0+ (no
// fault status registers): a HardFault, ICSR.VECTACTIVE 3.
#include <kvasir/Runtime/CrashRecord.hpp>
#include <kvasir/StartUp/StartUp.hpp>

// The policy goes before anything instantiates the fault handler or the panic path.
template<>
struct Kvasir::CrashRecord::RecordFormat<Kvasir::Tag::User> {
    using type = Kvasir::CrashRecord::Full<{.stackBytes = 256}>;
};

#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/Util/Persistent.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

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

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         RebootingFaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
constexpr bool m33 = Kvasir::Chip::part != Kvasir::Chip::Part::rp2040;

// No bus slave: bits 31:28 = 3 decode to nothing (RP2350 datasheet 2.2 Table 8, RP2040 Table 16:
// "Unmapped address ranges raise a bus error when accessed").
constexpr std::uint32_t badAddress = 0x3000'0000U;

enum class Trigger : std::uint8_t { udf, badLoad, unalignedDouble, stackOverflow, badPsp };

struct Step {
    Trigger          trigger;
    std::string_view what;
    std::uint32_t    cfsr;         // the CFSR bits expected (M33); 0 on the M0+
    bool             frameValid;   // whether the stacked frame survives
    bool             available;    // false: not on this core (said so, not failed)
};

// CFSR bits: UNDEFINSTR 16, UNALIGNED 24, STKOF 20, PRECISERR 9 + BFARVALID 15, STKERR 12 (Armv8-M ARM
// DDI0553B.y D1.2.11, D1.2.270 and D1.2.7, RP2350 datasheet Table 216).
constexpr std::array steps{
  Step{            Trigger::udf,                        "udf",               m33 ? 1U << 16 : 0U,  true, true},
  Step{        Trigger::badLoad,       "load from 0x30000000", m33 ? (1U << 9) | (1U << 15) : 0U,  true, true},
  Step{Trigger::unalignedDouble,     "ldrd at an odd address",                          1U << 24,  true,  m33},
  // the M0+ has no stack limit: an overflow runs off the bottom of RAM while stacking the fault and
  // locks the core up - no handler, no record
  Step{  Trigger::stackOverflow,             "stack overflow",                          1U << 20, false,  m33},
  // exception entry stacks to 0x30000000 and fails; the handler runs with PSP there and must not read it
  Step{         Trigger::badPsp, "udf with PSP at 0x30000020",               m33 ? 1U << 12 : 0U, false, true},
};

// The markers r4-r11 hold when a step faults.
constexpr std::array<std::uint32_t, 8> markers{0x4444'4444U,
                                               0x5555'5555U,
                                               0x6666'6666U,
                                               0x7777'7777U,
                                               0x8888'8888U,
                                               0x9999'9999U,
                                               0xAAAA'AAAAU,
                                               0xBBBB'BBBBU};

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xFA17'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED1U;   // a fault of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  printerWasListening;
    std::uint32_t                  next;
    std::uint32_t                  ok;
    std::uint32_t                  failed;
    std::uint32_t                  skipped;
};

[[gnu::section(".noInit")]] Tour volatile tour;

[[maybe_unused]] std::uint32_t volatile oddWords[3];   // ldrd from the middle of these

// The markers into r4-r11 and the fault, in one asm block so nothing changes them in between.
#if defined(__thumb__) && __ARM_ARCH_ISA_THUMB == 1
    #define EXAMPLE96_MARKERS          \
        "ldr r0, =0x88888888       \n" \
        "mov r8, r0                \n" \
        "ldr r0, =0x99999999       \n" \
        "mov r9, r0                \n" \
        "ldr r0, =0xAAAAAAAA       \n" \
        "mov r10, r0               \n" \
        "ldr r0, =0xBBBBBBBB       \n" \
        "mov r11, r0               \n" \
        "ldr r4, =0x44444444       \n" \
        "ldr r5, =0x55555555       \n" \
        "ldr r6, =0x66666666       \n" \
        "ldr r7, =0x77777777       \n"
#else
    #define EXAMPLE96_MARKERS          \
        "ldr r4, =0x44444444       \n" \
        "ldr r5, =0x55555555       \n" \
        "ldr r6, =0x66666666       \n" \
        "ldr r7, =0x77777777       \n" \
        "ldr r8, =0x88888888       \n" \
        "ldr r9, =0x99999999       \n" \
        "ldr r10, =0xAAAAAAAA      \n" \
        "ldr r11, =0xBBBBBBBB      \n"
#endif
#define EXAMPLE96_CLOBBERS "r0", "r1", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "memory"

// Deep enough to run past MSPLIM: each call keeps 256 bytes of its own. The limit is far beyond
// any stack (the compiler does not know it is never reached).
std::uint32_t volatile recursionLimit = 0xFFFF'FFFFU;
constexpr std::size_t recurseLocals   = 64;
// recurse()'s largest single step down the stack: its locals, the canary, saved registers, alignment
constexpr std::uint32_t recurseFrameBound = sizeof(std::uint32_t) * recurseLocals + 64;

[[gnu::noinline]] std::uint32_t recurse(std::uint32_t depth) {
    std::uint32_t volatile local[recurseLocals]{};
    local[depth % recurseLocals] = depth;
    if(depth == recursionLimit) { return 0; }
    return recurse(depth + 1) + local[(depth + 1) % recurseLocals];
}

[[gnu::noinline]] void setOff(Trigger t) {
    switch(t) {
    case Trigger::udf:
        asm volatile(EXAMPLE96_MARKERS "udf #1 \n .ltorg \n" ::: EXAMPLE96_CLOBBERS);
        break;
    case Trigger::badLoad:
        asm volatile(EXAMPLE96_MARKERS "ldr r1, =%c[bad] \n ldr r0, [r1] \n b 1f \n .ltorg \n 1: \n"
                     :
                     : [bad] "i"(badAddress)
                     : EXAMPLE96_CLOBBERS);
        break;
    case Trigger::unalignedDouble:
#if !(defined(__thumb__) && __ARM_ARCH_ISA_THUMB == 1)
        // LDRD needs a word-aligned address whatever CCR.UNALIGN_TRP says: UNALIGNED UsageFault
        asm volatile(EXAMPLE96_MARKERS "ldrd r0, r1, [%[at]] \n b 1f \n .ltorg \n 1: \n"
                     :
                     : [at] "r"(reinterpret_cast<std::uintptr_t>(&oddWords[0]) + 2)
                     : EXAMPLE96_CLOBBERS);
#endif
        break;
    case Trigger::stackOverflow: (void)recurse(0); break;
    case Trigger::badPsp:
        // thread mode onto PSP (CONTROL.SPSEL), PSP at an address no bus slave decodes, then fault: one block,
        // so no compiled push runs on the bad stack
        asm volatile(".syntax unified \n" EXAMPLE96_MARKERS
                     "ldr r0, =%c[psp] \n msr psp, r0 \n mrs r0, control \n"
                     "movs r1, #2 \n orrs r0, r1 \n msr control, r0 \n isb \n udf #1 \n b 1f \n "
                     ".ltorg \n 1: \n"
                     :
                     : [psp] "i"(badAddress + 0x20U)
                     : EXAMPLE96_CLOBBERS);
        break;
    }
}

bool expect(bool             good,
            std::string_view what) {
    if(!good) { UC_LOG_E("FAULTREC|FAIL|{}", what); }
    return good;
}

// The record against the step that set it off.
bool check(Step const&                   s,
           std::uint32_t                 index,
           Kvasir::Boot::Previous const& previous) {
    if(!previous.fault) {
        UC_LOG_E("FAULTREC|CHECK|{}|{}|no fault record|FAIL", index, s.what);
        return false;
    }
    auto const& f         = *previous.fault;
    using F               = Kvasir::Fault::FullRecord;
    bool const frameValid = (f.flags & F::frameValid) != 0;
    bool       good       = true;
    good                  = expect(f.count == 1, "count") && good;
    good                  = expect(frameValid == s.frameValid, "frameValid") && good;
    good                  = expect((f.flags & F::calleeSaved) != 0, "calleeSaved") && good;
    // the asm steps load the markers; the overflow faults inside plain recursion
    if(s.trigger != Trigger::stackOverflow) {
        good = expect(f.r4 == markers[0] && f.r5 == markers[1] && f.r6 == markers[2]
                        && f.r7 == markers[3] && f.r8 == markers[4] && f.r9 == markers[5]
                        && f.r10 == markers[6] && f.r11 == markers[7],
                      "r4..r11 markers")
            && good;
    }
    good = expect(((f.flags >> F::coreShift) & 0xFU) == 0, "core 0") && good;
    if constexpr(m33) {
        good = expect((f.cfsr & s.cfsr) == s.cfsr, "cfsr bits") && good;
        good = expect((f.flags & F::faultRegs) != 0, "faultRegs") && good;
        if(s.trigger == Trigger::badLoad) { good = expect(f.bfar == badAddress, "bfar") && good; }
        if(s.trigger == Trigger::stackOverflow) {
            // Where MSP stands depends on the layout, not on the handler. recurse()'s own `push` / `sub sp` is
            // what crosses MSPLIM first, and that instruction faults without moving SP (Armv8-M ARM DDI0553B.y
            // B3.21 IBJHX, RQFPF). Only when the exception frame then does not fit above the limit is SP set to
            // the limit itself (RZLZG); when it fits, the frame is stacked and MSP stays above the limit by less
            // than one recursion frame. Which of the two depends on where the stack top lands modulo that frame.
            UC_LOG_I("FAULTREC|STKOF|msp={:#010x}|msplim={:#010x}|above the limit by {} B",
                     f.msp,
                     f.msplim,
                     f.msp - f.msplim);
            good = expect(f.msp >= f.msplim && f.msp - f.msplim < recurseFrameBound,
                          "msplim <= msp < msplim + one recursion frame")
                && good;
        }
    } else {
        good = expect((f.icsr & 0x1FFU) == 3, "icsr VECTACTIVE == HardFault") && good;
        good = expect((f.flags & F::faultRegs) == 0, "no fault registers on the M0+") && good;
    }
    if(frameValid) { good = expect(f.sp != 0, "sp") && good; }
    auto const stack = Kvasir::Fault::lastStack<256>.load();
    if(s.trigger == Trigger::badPsp) {
        // the frame is not read, and the snapshot copies nothing from outside RAM
        good
          = expect(f.psp == badAddress && (f.excReturn & (1U << 2)) != 0, "psp, EXC_RETURN on PSP")
         && good;
        good = expect(f.pc == 0 && f.sp == 0, "no frame registers") && good;
        good = expect(stack && stack->bytes == 0 && stack->from == badAddress
                        && (f.flags & F::stackCopied) != 0,
                      "empty stack snapshot from PSP")
            && good;
    } else {
        good
          = expect(stack && stack->bytes > 0 && (f.flags & F::stackCopied) != 0, "stack snapshot")
         && good;
    }
    UC_LOG_I(
      "FAULTREC|CHECK|{}|{}|{}|cfsr={:#010x}|bfar={:#010x}|pc={:#010x}|sp={:#010x}|stack={}B "
      "from {:#010x}",
      index,
      s.what,
      std::string_view{good ? "ok" : "FAIL"},
      f.cfsr,
      f.bfar,
      f.pc,
      f.sp,
      stack ? stack->bytes : 0U,
      stack ? stack->from : 0U);
    return good;
}

// The CRC at work: one flipped bit in a stored Persistent value, and it reads as nothing.
struct ProbeTag {
    static constexpr std::uint32_t id = Kvasir::persistentId("KPRB");
};

[[gnu::section(".noInit")]] Kvasir::Persistent<std::array<std::uint32_t, 4>, ProbeTag> probe;

bool crcCheck() {
    probe.store({1, 2, 3, 4});
    bool const before = probe.load().has_value();
    // bit 7 of the record's fourth word (the value's third), flipped in place by the record's test hook
    Kvasir::Test::corruptStoredRecord(probe, 3 * 32 + 7);
    bool const after = probe.load().has_value();
    UC_LOG_I("FAULTREC|CHECK|crc|stored {} / one bit flipped {}|{}",
             before,
             after,
             std::string_view{before && !after ? "ok" : "FAIL"});
    return before && !after;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause    = Kvasir::PM::resetCause();
    auto const previous = Kvasir::Boot::takePrevious();
    // the boot report from its parts: the version and reset cause, then each record through its formatter
    // (kvasir/Runtime/CrashLog.hpp) - the same lines logBoot(cause, previous) prints
    Kvasir::Boot::logBoot(cause, Kvasir::Boot::Previous{});
    if(previous.fault) { Kvasir::Fault::logFault(*previous.fault); }
    if(previous.panic) { Kvasir::Panic::logPanic(*previous.panic); }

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
        UC_LOG_I("96_fault_records: reset cause {}: the tour starts ({} steps)",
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
        UC_LOG_I("FAULTREC|SKIP|{}|{}|not on this core", tour.next, steps[tour.next].what);
        tour.skipped = tour.skipped + 1;
        tour.next    = tour.next + 1;
    }

    if(tour.next < steps.size()) {
        auto const k = tour.next;
        tour.next    = k + 1;
        UC_LOG_I("FAULTREC|STEP|{}|{}", k, steps[k].what);
        auto const until = Clock::now() + 50ms;
        while(Clock::now() < until) {}
        tour.expect              = Tour::expectValue;
        tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
        setOff(steps[k].trigger);
        tour.expect = 0;
        tour.failed = tour.failed + 1;
        UC_LOG_E("FAULTREC|CHECK|{}|{}|did not fault|FAIL", k, steps[k].what);
    }

    if(crcCheck()) {
        tour.ok = tour.ok + 1;
    } else {
        tour.failed = tour.failed + 1;
    }
    UC_LOG_I("FAULTREC|DONE|ok={}|failed={}|skipped={}", tour.ok, tour.failed, tour.skipped);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
