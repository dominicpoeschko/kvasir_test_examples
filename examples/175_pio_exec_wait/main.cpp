// 175_pio_exec_wait: StateMachine::execWait(), the forced instruction that waits until it has
// completed, bounded. State machine 0 of PIO0 runs a pinless echo (`pull`, `mov isr, osr`,
// `push`) and sits stalled in its `pull`; every second four checks run against it and one CHECK
// line per check is logged, then `PIOEXEC|DONE|ok=..|fail=..`.
//
// What it shows
//   - execWait(instr) under the image's wait policy (the default, Unbounded here): three forced
//     instructions that do not stall - `set x, 5`, `mov isr, x`, `push` - complete at once
//     (RP2040 datasheet 3.5.7 / RP2350 11.5.7: no delay, no divider) and put 5 into the RX FIFO,
//     while the machine's own program stays stalled in its `pull`
//   - execWait<Bound, Policy>(instr) with a bound and OnTimeout::Report: `wait 1 irq 7` (nothing
//     raises PIO IRQ 7) stalls for good; the wait gives up after its bound, returns
//     WaitResult{.timedOut = true} and writes a NOP to INSTR, which drops the latched instruction
//     (same sections) - execStalled() reads false again
//   - the machine recovers by itself: after that the echo program still answers (0x1234 in, 0x1234
//     out)
//   - the default bound, Kvasir::Chip::PioExecBound (1 ms, chip_rp_common WaitBounds.hpp), as a
//     compile-time fact
#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

namespace HW {
struct EchoSmConfig {
    static constexpr auto   clockSpeed  = HW::clockSpeedValue;
    static constexpr auto   pioInstance = 0;
    static constexpr auto   smInstance  = 0;
    static constexpr double clockDiv    = 1.0;
};
}   // namespace HW

using Clock = HW::SystickClock;

// Each word the TX FIFO hands over goes straight back out of the RX FIFO.
struct EchoProgram : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.pull();                          // pull block
    a.mov(MovDst::isr, MovSrc::osr);   // mov isr, osr
    a.push();                          // push block
})> {};

using Sm = Kvasir::Pio::StateMachine<EchoProgram, HW::EchoSmConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Sm>;

namespace {
// One instruction word, written with the builder.
consteval std::uint16_t instr(auto f) {
    return Kvasir::Pio::assemble([&](Kvasir::Pio::Asm& a) { f(a); }).words[0];
}

using namespace Kvasir::Pio;
constexpr auto setX5     = instr([](Asm& a) { a.set(Set::x, 5); });
constexpr auto movIsrX   = instr([](Asm& a) { a.mov(MovDst::isr, MovSrc::x); });
constexpr auto push      = instr([](Asm& a) { a.push(); });
constexpr auto waitIrq7  = instr([](Asm& a) { a.wait(1, Wait::irq, 7); });
constexpr auto stallPoll = 1'000U;
using StallBound         = Kvasir::Register::Bound::Polls<stallPoll>;

// (4) the default form: PioExecBound under the image's policy, returning a WaitResult
static_assert(std::is_same_v<decltype(Sm::execWait(Enc::nop)),
                             Kvasir::Register::WaitResult>);
static_assert(std::is_same_v<Kvasir::Chip::PioExecBound,
                             Kvasir::Register::MicrosecondsBound<1'000>>);

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("PIOEXEC|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("PIOEXEC|CHECK|{}|FAIL", what);
    }
}

// A word out of the RX FIFO within a bounded number of polls: a broken machine is a FAIL line,
// not a hang.
bool popWithin(std::uint32_t& v) {
    for(std::uint32_t n = 0; n < 10'000; ++n) {
        if(!Sm::rxEmpty()) {
            v = Sm::pop();
            return true;
        }
    }
    return false;
}

void round() {
    // (1) three forced instructions that do not stall, default form
    auto const    r1 = Sm::execWait(setX5);
    auto const    r2 = Sm::execWait(movIsrX);
    auto const    r3 = Sm::execWait(push);
    std::uint32_t v{};
    bool const    got = popWithin(v);
    judge(!r1.timedOut && !r2.timedOut && !r3.timedOut && got && v == 5,
          "set/mov/push forced, pop 5");
    if(!got || v != 5) { UC_LOG_E("PIOEXEC|got {} value {}", got, v); }

    // (2) a forced instruction that never completes, bounded and reported
    auto const r = Sm::execWait<StallBound, Kvasir::Register::OnTimeout::Report>(waitIrq7);
    judge(r.timedOut && r.polls == stallPoll, "wait irq 7 timed out after its bound");
    judge(!Sm::execStalled(), "the NOP cleared EXEC_STALLED");

    // (3) the program runs again
    bool const pushed = Sm::tryPush(0x1234);
    v                 = 0;
    bool const back   = pushed && popWithin(v);
    judge(back && v == 0x1234, "echo answers after the timeout");

    // recover whatever a failed check left: an empty RX FIFO, the program at its start
    if(!back || Sm::execStalled()) {
        Sm::setEnabled(false);
        Sm::clearFifos();
        Sm::restart();
        Sm::setEnabled(true);
    }
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "175_pio_exec_wait: execWait on PIO0 SM0 (echo program), default bound {} polls, "
      "the stall check {} polls",
      Kvasir::Chip::PioExecBound::polls,
      stallPoll);

    HW::Every<Clock> tick{1s};
    while(true) {
        if(tick.due()) {
            apply(set(HW::Pin::led{}));
            round();
            apply(clear(HW::Pin::led{}));
            UC_LOG_I("PIOEXEC|DONE|ok={}|fail={}", ok, fail);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
