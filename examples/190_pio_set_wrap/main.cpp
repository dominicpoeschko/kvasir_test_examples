// 190_pio_set_wrap: StateMachine::setWrap<Bottom, Top>() - another wrap at run time - and restartState(), the
// restart without a jump. No wiring. Every second one round of checks, one `PIOWRAP|CHECK` line each, then
// `PIOWRAP|DONE|ok=..|fail=..`.
//
// What it shows
//   - setWrap<Bottom, Top>() (pico-sdk pio_sm_set_wrap): EXECCTRL WRAP_BOTTOM / WRAP_TOP of one machine, both offsets
//     in the program, relocated by its offset (A and B load it at offset 16, so the relocation is checked). Two
//     machines A and B run the same five-instruction program, `jmp x--`
//     followed by four `nop`s, so X goes down once per pass through the wrap. Each round one of them runs it whole
//     (its .wrap, 5 instructions a pass) and the other with setWrap<0, 2>() (3 a pass); the next round they swap, and
//     setWrap<0, 4>() puts the program's own wrap back. Started in step (Pio::startInSync) and stopped in step (one
//     store to CTRL's CLR alias), both ran the same number of cycles, so 3 x (3-wrap passes) and 5 x (5-wrap passes)
//     agree within one pass. X is read by forced instructions (`mov isr, x`, `push`) with the machine stopped: no FIFO
//     in the measured loop, so nothing can stall it
//   - the counts against the gate: the passes times their length are the 1 ms gate in PIO cycles (clock divider 1,
//     clk_sys) within 1 %
//   - restartState(): SM_RESTART and CLKDIV_RESTART in one store, no jmp. Machine C idles in `jmp park`; a forced
//     `wait 1 irq 7` (nothing raises IRQ 7) stalls it, EXECCTRL.EXEC_STALLED reads 1; restartState() clears "any
//     stalled instruction written to SMx_INSTR" (CTRL.SM_RESTART, RP2040 datasheet md l.21036, RP2350 md l.49690) and
//     EXEC_STALLED reads 0. The PC is logged before and after: the RP2040's row says SM_RESTART leaves it, the
//     RP2350's row does not name it - the line records what the silicon does
//   - must-fail: -DEXAMPLE190_WRAP_OUTSIDE asks for setWrap<0, 5>() on the five-instruction program and stops the
//     compile at setWrap's static_assert (ctest 190_pio_set_wrap_outside, label must_fail)
#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// X down once per pass: `jmp x-- next` (taken or not, it goes to the next instruction and decrements X), then four
// nops. The program's wrap is the whole of it; setWrap<0, 2>() makes a pass three instructions.
struct CountPasses : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.jmp(Cond::xDec, "next");   // jmp x-- next
    a.label("next");
    a.nop();
    a.nop();   // offset 2: the short wrap's top
    a.nop();
    a.nop();   // offset 4: the program's .wrap
})> {
    static constexpr unsigned longPass  = 5;
    static constexpr unsigned shortPass = 3;
};

// Machine C's idle loop.
struct Park : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.label("park");
    a.jmp("park");
})> {};

namespace HW {
struct Pio0Base {
    static constexpr auto   clockSpeed  = HW::clockSpeedValue;
    static constexpr auto   pioInstance = 0;
    static constexpr double clockDiv    = 1.0;
};

// A and B share CountPasses at offset 16, so setWrap's relocation by the program's offset is what the counts check
// (an unrelocated wrap would point at slots 0..4, which hold no program).
struct SmA : Pio0Base {
    static constexpr auto smInstance    = 0;
    static constexpr auto programOffset = 16;
    static constexpr bool startEnabled  = false;   // started by the round, in step with B
};

struct SmB : Pio0Base {
    static constexpr auto smInstance    = 1;
    static constexpr auto programOffset = 16;
    static constexpr bool startEnabled  = false;
};

struct SmC : Pio0Base {
    static constexpr auto smInstance    = 2;
    static constexpr auto programOffset = 8;   // a slot of its own, apart from CountPasses at 16
};
}   // namespace HW

using A = Kvasir::Pio::StateMachine<CountPasses, HW::SmA>;
using B = Kvasir::Pio::StateMachine<CountPasses, HW::SmB>;
using C = Kvasir::Pio::StateMachine<Park, HW::SmC>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         A,
                                         B,
                                         C>;

namespace {
using namespace Kvasir::Pio;

consteval std::uint16_t instr(auto f) {
    return assemble([&](Asm& a) { f(a); }).words[0];
}

constexpr auto xAllOnes
  = instr([](Asm& a) { a.mov(MovDst::x, MovSrc::null, MovOp::invert); });         // mov x, ~null
constexpr auto isrX     = instr([](Asm& a) { a.mov(MovDst::isr, MovSrc::x); });   // mov isr, x
constexpr auto push     = instr([](Asm& a) { a.push(false, false); });            // push noblock
constexpr auto waitIrq7 = instr([](Asm& a) { a.wait(1, Wait::irq, 7); });         // wait 1 irq 7

constexpr std::uint32_t gateCycles
  = HW::clockSpeedValue / 1000;   // the PIO runs at clk_sys (divider 1)

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("PIOWRAP|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("PIOWRAP|CHECK|{}|FAIL", what);
    }
}

// A stopped machine's X through its RX FIFO; empty if the push never arrives.
template<typename Sm>
std::optional<std::uint32_t> readX() {
    Sm::exec(isrX);
    Sm::exec(push);
    for(std::uint32_t n = 0; n < 10'000; ++n) {
        if(auto const v = Sm::tryPop()) { return v; }
    }
    return std::nullopt;
}

template<typename Sm>
void prepare() {
    Sm::clearFifos();
    Sm::restartAt(0);   // registers and divider phase cleared, the program from its start
    Sm::exec(xAllOnes);
}

// One gate: A and B started in step, stopped in step ~1 ms later; the passes each made.
struct Passes {
    std::optional<std::uint32_t> a, b;
};

Passes gate() {
    prepare<A>();
    prepare<B>();
    Kvasir::Pio::startInSync<A, B>();
    auto const until = Clock::now() + 1ms;
    while(Clock::now() < until) {}
    apply(Kvasir::Register::atomic(clear(A::smEnable),
                                   clear(B::smEnable)));   // one store: the same cycle
    Passes r{readX<A>(), readX<B>()};
    if(r.a) { r.a = ~*r.a; }
    if(r.b) { r.b = ~*r.b; }
    return r;
}

// `shortOnA`: A runs the three-instruction wrap, B the program's own; else the other way round.
void wrapRound(bool shortOnA) {
    if(shortOnA) {
        A::setWrap<0, 2>();
        B::setWrap<0, 4>();
    } else {
        A::setWrap<0, 4>();
        B::setWrap<0, 2>();
    }
    auto const p = gate();
    if(!p.a || !p.b) {
        judge(false, "both machines answered");
        return;
    }
    auto const shortPasses = shortOnA ? *p.a : *p.b;
    auto const longPasses  = shortOnA ? *p.b : *p.a;
    auto const shortCycles = shortPasses * CountPasses::shortPass;
    auto const longCycles  = longPasses * CountPasses::longPass;
    auto const diff
      = shortCycles > longCycles ? shortCycles - longCycles : longCycles - shortCycles;
    UC_LOG_I(
      "PIOWRAP|{} 3-wrap: {} passes ({} cycles), {} 5-wrap: {} passes ({} cycles), {} apart, gate "
      "{} cycles",
      shortOnA ? "A" : "B",
      shortPasses,
      shortCycles,
      shortOnA ? "B" : "A",
      longPasses,
      longCycles,
      diff,
      gateCycles);
    judge(diff < CountPasses::longPass,
          shortOnA ? "A 3:B 5 in step, within one pass" : "A 5:B 3 in step, within one pass");
    auto const off = longCycles > gateCycles ? longCycles - gateCycles : gateCycles - longCycles;
    judge(off < gateCycles / 100, "passes x length = the 1 ms gate within 1 %");
}

void restartRound() {
    C::exec(waitIrq7);
    bool const stalled  = C::execStalled();
    auto const pcBefore = C::pc();
    C::restartState();
    bool const after   = C::execStalled();
    auto const pcAfter = C::pc();
    UC_LOG_I("PIOWRAP|restartState: EXEC_STALLED {} -> {}, pc {} -> {}",
             stalled,
             after,
             pcBefore,
             pcAfter);
    judge(stalled && !after, "restartState cleared the stalled forced wait");
}
}   // namespace

#ifdef EXAMPLE190_WRAP_OUTSIDE
// must-fail: offset 5 is past the program's last instruction
[[maybe_unused]] void wrapOutside() { A::setWrap<0, 5>(); }
#endif

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "190_pio_set_wrap: PIO0 SM0/SM1 count passes of a {}- and a {}-instruction wrap over a 1 ms "
      "gate "
      "({} cycles), SM2 for restartState",
      CountPasses::shortPass,
      CountPasses::longPass,
      gateCycles);

    HW::Every<Clock> tick{1s};
    while(true) {
        if(tick.due()) {
            apply(set(HW::Pin::led{}));
            wrapRound(true);
            wrapRound(false);
            restartRound();
            apply(clear(HW::Pin::led{}));
            UC_LOG_I("PIOWRAP|DONE|ok={}|fail={}", ok, fail);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
