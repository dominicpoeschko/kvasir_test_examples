// 152_core_contract: what the core package states about itself, and the core primitives every layer above uses.
// Judges itself: CORE|DONE|ok=..|fail=..
//
// What it shows
//   - core/Features.hpp: the KVASIR_CORE_* macros (0 or 1) of this core, logged
//   - Kvasir::Core::haltingDebug() (cortex_common/Debug.hpp): on/off on the Cortex-M33 (DHCSR.C_DEBUGEN, under the
//     printer `on`), `unknown` on the Cortex-M0+ (software cannot read DHCSR) - judged against
//     KVASIR_CORE_HAS_DEBUGEN_READ
//   - Kvasir::Core::exceptionNumber() (core/Special.hpp): 0 in thread mode, 16 + IRQ inside an interrupt (a spare
//     NVIC line pended by software: 26 on the RP2040, 46 on the RP2350)
//   - Nvic::IsrsFor: the spare line's handler installed through it (same type as a hand-written Isr list)
//   - the one PRIMASK API (core/InterruptMask.hpp): an IrqGuard nested in an IrqGuard, PRIMASK read back after each
//     step (each writes back what it found: 1 for the inner, 0 for the outer), wasMasked()
//   - an IrqState split over two functions (a lock's lock/unlock): a spare line pended while masked is held, and taken
//     AT restore() - the handler's count read right after it (msr primask + isb: the isb makes the lowered PRIMASK
//     visible before the next instruction)
//   - Nvic::CountedLineMask nested twice around the spare line: pended while masked, the handler runs only after the
//     outer unmask
//   - Startup::Core::SecondaryCoreTraits::cpacrEnable of this core, logged
//   - Kvasir::Core::spinCycles<N>() / spinCycles(n) (core/Delay.hpp): at least N core cycles, counted by SysTick (the
//     processor clock) with interrupts masked; and not more than 3 N (a turn of its loop is 2-3 cycles)
#include "Board.hpp"
#include "Periodic.hpp"

#include <atomic>
#include <chrono>
#include <core/Delay.hpp>
#include <core/Features.hpp>
#include <core/Special.hpp>
#include <cortex_common/Debug.hpp>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
#ifdef KVASIR_CHIP_RP2040
constexpr int spareIrq
  = 26;   // spare_0: NVIC line 26, tied to zero, pended by software only (RP2040 DS 2.3.2)
#else
constexpr int spareIrq = 46;   // spare_0 (RP2350 DS Table 95)
#endif
using Spare = Kvasir::Nvic::Index<spareIrq>;

std::atomic<std::uint32_t> taken{};
std::atomic<std::uint32_t> seenException{};

// the spare line's handler: counts and records the exception number it ran under
struct SpareLine {
    static void onIrq() {
        seenException.store(Kvasir::Core::exceptionNumber(), std::memory_order_relaxed);
        taken.fetch_add(1, std::memory_order_relaxed);
    }

    using Isr = Kvasir::Nvic::IsrsFor<std::addressof(onIrq), brigand::list<Spare>>;
    static_assert(std::is_same_v<Isr,
                                 brigand::list<Kvasir::Nvic::Isr<std::addressof(onIrq),
                                                                 Spare>>>,
                  "IsrsFor is the hand-written list");

    static constexpr auto initStepInterruptConfig
      = list(Kvasir::Nvic::makeSetPriority<1>(Spare{}), Kvasir::Nvic::makeClearPending(Spare{}));
    static constexpr auto initStepPeripheryEnable = list(Kvasir::Nvic::makeEnable(Spare{}));
};

std::uint8_t maskDepth{};
using SpareMask = Kvasir::Nvic::CountedLineMask<brigand::list<Spare>, maskDepth>;

std::uint32_t ok{};
std::uint32_t fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("CORE|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

constexpr std::string_view nameOf(Kvasir::Core::HaltingDebug h) {
    switch(h) {
    case Kvasir::Core::HaltingDebug::off:     return "off";
    case Kvasir::Core::HaltingDebug::on:      return "on";
    case Kvasir::Core::HaltingDebug::unknown: return "unknown";
    }
    return "?";
}

// wait a little for a pended interrupt to be taken (it is taken at once when unmasked)
bool waitTaken(std::uint32_t count) {
    for(int i = 0; i != 1000; ++i) {
        if(taken.load(std::memory_order_relaxed) == count) { return true; }
    }
    return taken.load(std::memory_order_relaxed) == count;
}

// The core cycles `wait` took, by SysTick: it counts the processor clock down through 24 bits (SYST_RVR.RELOAD 23:0,
// DDI0419E B3.3.4 / DDI0553B D1.2.243), so a wait below 2^24 cycles is one difference. Interrupts masked.
template<typename Wait>
std::uint32_t systickCycles(Wait wait) {
    using Cvr = Kvasir::Peripheral::SYSTICK::Registers<>::CVR;
    Kvasir::Core::IrqGuard const guard{};
    std::uint32_t const          before = get<0>(apply(read(Cvr::current)));
    wait();
    std::uint32_t const after = get<0>(apply(read(Cvr::current)));
    return (before - after) & 0x00FF'FFFFU;
}

// an IrqState whose start and end are in two functions, as a lock's lock() and unlock()
[[gnu::noinline]] Kvasir::Core::IrqState beginSplit() {
    return Kvasir::Core::IrqState::saveAndMask();
}

// restore, then the handler's count at once: the next instruction after restore()'s isb
[[gnu::noinline]] std::uint32_t endSplit(Kvasir::Core::IrqState state) {
    state.restore();
    return taken.load(std::memory_order_relaxed);
}
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         SpareLine>;

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    UC_LOG_I(
      "CORE|FEATURES|armv6m={}|armv7em={}|armv8mMain={}|cycleCounter={}|debugenRead={}|stackLimits="
      "{}|"
      "faultStatus={}",
      KVASIR_CORE_ARMV6M,
      KVASIR_CORE_ARMV7EM,
      KVASIR_CORE_ARMV8M_MAIN,
      KVASIR_CORE_HAS_CYCLE_COUNTER,
      KVASIR_CORE_HAS_DEBUGEN_READ,
      KVASIR_CORE_HAS_STACK_LIMITS,
      KVASIR_CORE_HAS_FAULT_STATUS);
    UC_LOG_I("CORE|SECONDARY|cpacrEnable={:#010x}",
             Kvasir::Startup::Core::SecondaryCoreTraits::cpacrEnable);

    auto const halting = Kvasir::Core::haltingDebug();
    UC_LOG_I("CORE|HALTING|{}", nameOf(halting));
    judge(KVASIR_CORE_HAS_DEBUGEN_READ ? halting != Kvasir::Core::HaltingDebug::unknown
                                       : halting == Kvasir::Core::HaltingDebug::unknown,
          "haltingDebug() is unknown exactly where DHCSR cannot be read");

    judge(Kvasir::Core::exceptionNumber() == 0 && Kvasir::Core::ipsr() == 0,
          "thread mode: exception number 0");

    // the spare line, pended by software: taken at once, under exception 16 + IRQ
    apply(Kvasir::Nvic::makeSetPending(Spare{}));
    judge(waitTaken(1), "the spare line's handler ran (installed through Nvic::IsrsFor)");
    UC_LOG_I("CORE|ISR|exception={}", seenException.load(std::memory_order_relaxed));
    judge(seenException.load(std::memory_order_relaxed) == 16U + spareIrq,
          "inside it: exception number 16 + IRQ");

    // PRIMASK through the one API: each IrqGuard writes back what it found
    {
        Kvasir::Core::IrqGuard const outer{};
        bool const                   inOuter = Kvasir::Core::irqsMasked();
        bool                         inInner{};
        {
            Kvasir::Core::IrqGuard const inner{};
            inInner = Kvasir::Core::irqsMasked();
            judge(inner.wasMasked() && !outer.wasMasked(),
                  "the inner IrqGuard found PRIMASK = 1, the outer 0");
        }
        bool const afterInner = Kvasir::Core::irqsMasked();
        judge(inOuter && inInner && afterInner,
              "PRIMASK 1 inside, and still 1 after the inner IrqGuard");
    }
    judge(!Kvasir::Core::irqsMasked(), "PRIMASK 0 after the outer IrqGuard");

    // IrqState over two functions: the spare line pended while masked is held, and taken at restore()
    {
        auto const state  = beginSplit();
        bool const masked = Kvasir::Core::irqsMasked();
        apply(Kvasir::Nvic::makeSetPending(Spare{}));
        bool const          held      = !waitTaken(2);
        std::uint32_t const atRestore = endSplit(state);
        judge(!state.wasMasked() && masked && held,
              "IrqState::saveAndMask(): found 0, PRIMASK 1, a pended line held");
        judge(atRestore == 2 && !Kvasir::Core::irqsMasked(),
              "the pended line is taken at IrqState::restore() (msr primask + isb)");
    }

    // CountedLineMask nested twice: pended while masked, taken only after the outer unmask
    SpareMask::mask();
    SpareMask::mask();
    apply(Kvasir::Nvic::makeSetPending(Spare{}));
    bool const heldOuter = !waitTaken(3);
    SpareMask::unmask();
    bool const heldInner = !waitTaken(3);
    judge(heldOuter && heldInner && SpareMask::depth() == 1,
          "masked twice, unmasked once: the line stays masked");
    SpareMask::unmask();
    judge(waitTaken(3) && SpareMask::depth() == 0,
          "after the outer unmask the pended line is taken");

    // Core::spinCycles: at least N cycles, both forms; at most 3 N + the two SysTick reads
    constexpr std::uint32_t nValue = 10'000;
    std::uint32_t volatile n       = nValue;   // a count only known at run time
    auto const compileTime         = systickCycles([] { Kvasir::Core::spinCycles<nValue>(); });
    auto const runTime             = systickCycles([&] { Kvasir::Core::spinCycles(n); });
    UC_LOG_I("CORE|SPIN|asked={}|compileTime={}|runTime={}", nValue, compileTime, runTime);
    judge(compileTime >= nValue && compileTime <= 3 * nValue + 64,
          "spinCycles<N>() takes at least N cycles");
    judge(runTime >= nValue && runTime <= 3 * nValue + 64, "spinCycles(n) takes at least n cycles");

    UC_LOG_I("CORE|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
