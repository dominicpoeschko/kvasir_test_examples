// 203_fault_own_stack: the fault handler on a stack of its own (Fault::Options::stackBytes), for an image whose main
// keeps more in its frame than a fault reserve leaves alone. Two boots; judges itself: OWNSTACK|DONE|ok=..|fail=..
//
// main() holds 24 KiB in its own frame - more than Fault::HandlerFor's default reserve of 16 KiB - and faults (udf)
// from a function it calls, below that block. A handler below the reserve would set its SP 16 KiB under the stack's top,
// inside the block, and its record, clean-up and reaction would overwrite what main held; the static stack bound says so
// at link time (STACK_BOUND_CHECK: "bound without the fault class > the fault reserve"). HandlerFor<{.stackBytes =
// 2048}> runs on 2 KiB of .bss instead, whatever the depth of the faulting context.
//   1 fill the block with a pattern, fault below it. The handler records the fault on its own stack, runs the clean-up
//     (the fatal start) and then the image's FaultReaction: still on that stack, it counts the block's intact words and
//     notes its own SP into .noInit, then reboots through the boot ROM;
//   2 the boot report prints the fault record; the checks: one fault, its stacked PC in faultBelow(), the faulting SP
//     under the block, the reaction's SP inside the handler's own stack, and every word of main's block intact when the
//     reaction ran.
//
// What it shows
//   - Kvasir::Fault::HandlerFor<{.stackBytes = N}> (kvasir/Runtime/FaultHandler.hpp): the handler's own stack, its top
//     HandlerFor<...>::ownStackTop(); the faulting context's frames survive the handler.
//   - STACK_BOUND_CHECK on it (Kvasir_SDK cmake/tools/stack_bound.py own_stack()): the handler's path plus a nested
//     exception frame against its own stack, which must not overlap the main one; the reserve rule does not apply.
//   - the hook Kvasir::Fault::FaultReaction: the reaction runs on the handler's stack, after the record and the clean-up.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
constexpr std::size_t ownStackBytes = 2048;
constexpr std::size_t heldBytes
  = 24 * 1024;   // more than the default reserve (Fault::Options::reserveBytes)
constexpr std::size_t   heldWords = heldBytes / 4;
constexpr std::uint32_t seed      = 0xA5C3'0F1EU;
static_assert(heldBytes > Kvasir::Fault::Options{}.reserveBytes,
              "the block must be more than a reserve below the stack's top leaves alone");

constexpr std::uint32_t patternOf(std::size_t i) {
    return seed ^ (static_cast<std::uint32_t>(i) * 2'654'435'761U);
}

std::uint32_t stackPointer() {
    std::uint32_t sp{};
    asm volatile("mrs %0, msp" : "=r"(sp));
    return sp;
}

// What the reaction found, kept in .noInit across the reboot it causes.
struct Verdict {
    static constexpr std::uint32_t magicValue = 0x0575'AC4BU;
    std::uint32_t                  magic;
    std::uint32_t                  intactWords;   // of main's block, counted by the reaction
    std::uint32_t                  reactionSp;    // MSP inside the reaction
    std::uint32_t                  heldFrom;      // main's block: its lowest address
};

[[gnu::section(".noInit")]] Verdict volatile verdict;

// main's block, for the reaction (written before the fault)
std::uint32_t const* volatile held{};
}   // namespace

// The fault's last act, on the handler's own stack: count main's block, note where it runs, reboot.
struct CheckThenReboot {
    [[noreturn]] void operator()() {
        std::uint32_t intact = 0;
        for(std::size_t i = 0; i < heldWords; ++i) { intact += held[i] == patternOf(i) ? 1U : 0U; }
        verdict.intactWords = intact;
        verdict.reactionSp  = stackPointer();
        verdict.magic       = Verdict::magicValue;
        Kvasir::Bootrom::reboot();
    }
};

template<>
struct Kvasir::Fault::FaultReaction<Kvasir::Tag::User> {
    using type = CheckThenReboot;
};

using OwnStackFaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.stackBytes = ownStackBytes}>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         OwnStackFaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
std::uint32_t ok{};
std::uint32_t fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("OWNSTACK|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// Below main's block: its frame and the exception frame the fault stacks lie under it.
[[gnu::noinline]] void faultBelow() { asm volatile("udf #3" ::: "memory"); }

void judgeTheFault(Kvasir::Boot::Previous const& previous) {
    auto const top    = reinterpret_cast<std::uintptr_t>(OwnStackFaultHandler::ownStackTop());
    auto const bottom = top - ownStackBytes;
    UC_LOG_I(
      "OWNSTACK|VERDICT|intact {} of {} words|reaction SP {:#010x}|own stack "
      "{:#010x}..{:#010x}|block from "
      "{:#010x}",
      verdict.intactWords,
      heldWords,
      verdict.reactionSp,
      bottom,
      top,
      verdict.heldFrom);
    judge(previous.fault.has_value() && previous.fault->count == 1, "one fault recorded");
    if(previous.fault) {
        auto const& f    = *previous.fault;
        auto const  code = reinterpret_cast<std::uintptr_t>(&faultBelow) & ~std::uintptr_t{1};
        judge((f.flags & Kvasir::Fault::FullRecord::frameValid) != 0 && f.pc >= code
                && f.pc < code + 16U,
              "the stacked PC is faultBelow()'s udf");
        judge(f.sp != 0 && f.sp < verdict.heldFrom, "the faulting SP lies under main's block");
    }
    // at most the top: a [[noreturn]] reaction may push nothing
    judge(verdict.reactionSp > bottom && verdict.reactionSp <= top,
          "the reaction ran on the handler's own stack");
    judge(verdict.intactWords == heldWords,
          "main's block intact after the record, the clean-up and the reaction");
}
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause    = Kvasir::PM::resetCause();
    auto const previous = Kvasir::Boot::takePrevious();
    Kvasir::Boot::logBoot(cause, previous);
    (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);

    // main's block, in main's own frame: the deepest thing the stack holds
    std::array<std::uint32_t, heldWords> block;
    for(std::size_t i = 0; i < heldWords; ++i) { block[i] = patternOf(i); }
    held = block.data();

    bool const afterTheFault = (cause == Kvasir::PM::ResetCause::watchdogTimer
                                || cause == Kvasir::PM::ResetCause::watchdogForce)
                            && verdict.magic == Verdict::magicValue;
    if(afterTheFault) {
        verdict.magic = 0;
        judgeTheFault(previous);
        UC_LOG_I("OWNSTACK|DONE|ok={}|fail={}", ok, fail);
    } else {
        verdict.magic = 0;
        verdict.heldFrom
          = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(block.data()));
        UC_LOG_I(
          "OWNSTACK|STEP|{} B held in main's frame from {:#010x}, SP {:#010x}: a udf below it",
          heldBytes,
          verdict.heldFrom,
          stackPointer());
        auto const until = Clock::now() + 50ms;   // the lines out before the fault
        while(Clock::now() < until) {}
        faultBelow();
        UC_LOG_E("OWNSTACK|FAIL|faultBelow() returned");
    }

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        // keeps the block alive: main's frame holds it to the end
        if(held[0] == 0x0BAD'F00DU) { UC_LOG_W("OWNSTACK|never"); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
