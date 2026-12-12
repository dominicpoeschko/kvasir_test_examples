// 182_pio_lockstep: the StateMachine extras nothing else used - machines started in step, the input synchroniser
// bypassed, the TX FIFO drained through the machine, and (RP2350) the RX FIFO as registers. No wiring: three pins,
// read back by the PIO through their own pads. Every second one round of checks, one `PIOSYNC|CHECK` line each, then
// `PIOSYNC|DONE|ok=..|fail=..`.
//
// What it shows
//   - Pio::startInSync<A, B>(): two machines' enables and clock-divider restarts in one CTRL write, so they run in
//     lockstep from the same cycle (CTRL.CLKDIV_RESTART: "the execution clocks of those state machines will run in
//     precise lockstep", RP2040 datasheet md l.21035, RP2350 md l.49689). Each counts loop turns (`jmp pin` + `jmp
//     x--`, two cycles a turn) until its jmp pin - the same SIO output for both - goes high: in step their counts are
//     equal, every round. Started by two setEnabled() calls instead, A counts more (said, for contrast)
//   - foreignPads for a jmp pin: the pad is the PinConfig's output (SIO); the machines map it and leave it alone
//   - inputSyncBypass: two machines each drive their own pin high (`set pins, 1`) and sample it on the next eight
//     cycles (`in pins, 1`). The edge is the machine's own, so the samples are the same every round: S through the
//     2-flip-flop input synchroniser, Y with it bypassed (INPUT_SYNC_BYPASS). The synchroniser "adds two cycles of
//     latency to input sampling" (RP2040 datasheet 3.5.6.3, md l.19240; RP2350 11.5.6.3, md l.47919): Y sees the
//     high two samples earlier
//   - drainTxFifo(): a stopped machine's TX FIFO with three words in it emptied through the machine (`pull noblock`
//     executed until TXEMPTY: autopull is off); its OSR holds the last word
//   - RP2350: rxEntry<I>() / setRxEntry<I>() - the RX FIFO's entries as registers (RXFx_PUTGETn with FJOIN_RX_PUT xor
//     FJOIN_RX_GET, RP2350 datasheet 11.4.8.2 / 11.4.9.2, md l.47048 / l.47099). A `.fifo txput` machine writes
//     entry 1 (`mov rxfifo[1], isr`, ~ of each word it pulls), the processor reads it; a `.fifo txget` machine reads
//     entry 2 (`mov osr, rxfifo[2]`), the processor writes it, and the machine shows it as PIO IRQ flag 0
#include "Board.hpp"
#include "Periodic.hpp"

#include <bit>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace HW {
using PinEdge   = Pin::pio_out0;   // A's and B's jmp pin: an SIO output
using PinSync   = Pin::pio_out1;   // S's own pin: synchronised
using PinBypass = Pin::pio_out2;   // Y's own pin: synchroniser bypassed

// the edge pin is the PinConfig's (SIO output, low at boot); S and Y set up their own pins
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeOutput(Pin::led{}), makeOutput(PinEdge{}));
};
}   // namespace HW

// Counts loop turns until the jmp pin reads high, then pushes the count once and parks. X starts at ~0 and goes down
// one a turn, so ~X is the count.
struct CountToEdge : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.mov(MovDst::x, MovSrc::null, MovOp::invert);   // mov x, ~null
    a.label("turn");
    a.jmp(Cond::pin, "seen");    // jmp pin seen
    a.jmp(Cond::xDec, "turn");   // jmp x-- turn
    a.label("seen");
    a.mov(MovDst::isr, MovSrc::x, MovOp::invert);   // mov isr, ~x
    a.push();                                       // push block
    a.label("park");
    a.jmp("park");
})> {
    static constexpr unsigned cyclesPerTurn = 2;
};

// Drives its own pin low, waits, drives it high and samples it on the next eight cycles, pushes the samples once and
// parks. ISR shifts right: sample k (1..8) ends in bit 23 + k, so `>> 24` is sample 1 in bit 0.
struct SampleOwnEdge : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.set(Set::pins, 0).delay(31);   // set pins, 0 [31]: low long enough
    a.set(Set::pins, 1);             // set pins, 1: the edge
    for(int i = 0; i != 8; ++i) {
        a.in(In::pins, 1);   // in pins, 1: one sample a cycle
    }
    a.push();   // push block
    a.label("park");
    a.jmp("park");
})> {
    static constexpr unsigned samples = 8;
};

// Each word the TX FIFO hands over goes back out of the RX FIFO (the drain check's machine, never started).
struct Echo : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.pull();                          // pull block
    a.mov(MovDst::isr, MovSrc::osr);   // mov isr, osr
    a.push();                          // push block
})> {};

namespace HW {
struct Pio0Base {
    static constexpr auto   clockSpeed   = HW::clockSpeedValue;
    static constexpr auto   pioInstance  = 0;
    static constexpr double clockDiv     = 1.0;
    static constexpr bool   startEnabled = false;   // started by the round
};

struct SmA : Pio0Base {
    static constexpr auto smInstance  = 0;
    static constexpr auto jmpPin      = brigand::list<PinEdge>{};
    static constexpr auto foreignPads = brigand::list<PinEdge>{};
};

struct SmB : Pio0Base {
    static constexpr auto smInstance  = 1;
    static constexpr auto jmpPin      = brigand::list<PinEdge>{};
    static constexpr auto foreignPads = brigand::list<PinEdge>{};
};

struct SamplerBase : Pio0Base {
    static constexpr auto programOffset = 8;   // after CountToEdge's seven slots
};

struct SmS : SamplerBase {
    static constexpr auto smInstance = 2;
    static constexpr auto setPins    = brigand::list<PinSync>{};
    static constexpr auto inPins     = brigand::list<PinSync>{};
};

struct SmY : SamplerBase {
    static constexpr auto smInstance      = 3;
    static constexpr auto setPins         = brigand::list<PinBypass>{};
    static constexpr auto inPins          = brigand::list<PinBypass>{};
    static constexpr auto inputSyncBypass = brigand::list<PinBypass>{};
};

struct SmD {
    static constexpr auto clockSpeed  = HW::clockSpeedValue;
    static constexpr auto pioInstance = 1;
    static constexpr auto smInstance  = 2;
    static constexpr auto programOffset
      = 16;   // PIO1: the RP2350's register machines use slots 0..14
    static constexpr double clockDiv     = 1.0;
    static constexpr bool   startEnabled = false;   // stays stopped: its TX FIFO fills
};
}   // namespace HW

using A = Kvasir::Pio::StateMachine<CountToEdge, HW::SmA>;
using B = Kvasir::Pio::StateMachine<CountToEdge, HW::SmB>;
using S = Kvasir::Pio::StateMachine<SampleOwnEdge, HW::SmS>;
using Y = Kvasir::Pio::StateMachine<SampleOwnEdge, HW::SmY>;
using D = Kvasir::Pio::StateMachine<Echo, HW::SmD>;

#ifdef KVASIR_CHIP_RP2350
// .fifo txput: each word pulled from the TX FIFO, inverted, into RX FIFO entry 1 - a status register the processor
// reads with rxEntry<1>()
struct StatusOut : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.pioVersion(1);
    a.fifo(Fifo::txput);
    a.pull();                                         // pull block
    a.mov(MovDst::isr, MovSrc::osr, MovOp::invert);   // mov isr, ~osr
    a.movToRx(1);                                     // mov rxfifo[1], isr
})> {};

// .fifo txget: RX FIFO entry 2 as a control register the processor writes with setRxEntry<2>(); the machine raises
// PIO IRQ flag 0 while it is not zero
struct ControlIn : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.pioVersion(1);
    a.fifo(Fifo::txget);
    a.label("top");
    a.movFromRx(2);                  // mov osr, rxfifo[2]
    a.mov(MovDst::x, MovSrc::osr);   // mov x, osr
    a.jmp(Cond::notX, "off");        // jmp !x off
    a.irq(0);                        // irq set 0
    a.jmp("top");
    a.label("off");
    a.irqClear(0);   // irq clear 0
})> {};

namespace HW {
struct StatusSm {
    static constexpr auto   clockSpeed  = HW::clockSpeedValue;
    static constexpr auto   pioInstance = 1;
    static constexpr auto   smInstance  = 0;
    static constexpr double clockDiv    = 1.0;
};

struct ControlSm {
    static constexpr auto   clockSpeed    = HW::clockSpeedValue;
    static constexpr auto   pioInstance   = 1;
    static constexpr auto   smInstance    = 1;
    static constexpr auto   programOffset = 8;   // after StatusOut's three slots
    static constexpr double clockDiv      = 1.0;
};
}   // namespace HW

using Status  = Kvasir::Pio::StateMachine<StatusOut, HW::StatusSm>;
using Control = Kvasir::Pio::StateMachine<ControlIn, HW::ControlSm>;
#endif

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         A,
                                         B,
                                         S,
                                         Y,
#ifdef KVASIR_CHIP_RP2350
                                         Status,
                                         Control,
#endif
                                         D>;

namespace {
using namespace Kvasir::Pio;

consteval std::uint16_t instr(auto f) {
    return assemble([&](Asm& a) { f(a); }).words[0];
}

constexpr auto movIsrOsr  = instr([](Asm& a) { a.mov(MovDst::isr, MovSrc::osr); });
constexpr auto pushNoWait = instr([](Asm& a) { a.push(false, false); });

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("PIOSYNC|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("PIOSYNC|CHECK|{}|FAIL", what);
    }
}

// A word out of a machine's RX FIFO within a bounded number of polls: a machine that never pushes is a FAIL line.
template<typename Sm>
std::optional<std::uint32_t> popWithin() {
    for(std::uint32_t n = 0; n < 100'000; ++n) {
        if(auto const v = Sm::tryPop()) { return v; }
    }
    return std::nullopt;
}

template<typename... Sms>
void stopAndRestart() {
    (Sms::setEnabled(false), ...);
    (Sms::clearFifos(), ...);
    (Sms::restartAt(0),
     ...);   // registers, delay and clock-divider phase cleared, the program from its start
}

struct Counts {
    std::optional<std::uint32_t> a, b;
};

// The machines count while the core waits, then the pin rises (one SIO store).
Counts edge() {
    for(int volatile n = 0; n < 200; n = n + 1) {}
    apply(set(HW::PinEdge{}));
    Counts const r{popWithin<A>(), popWithin<B>()};
    apply(clear(HW::PinEdge{}));
    return r;
}

void lockstep() {
    // (1) in step: one CTRL write starts A and B
    stopAndRestart<A, B>();
    Kvasir::Pio::startInSync<A, B>();
    auto const s = edge();
    if(!s.a || !s.b) {
        judge(false, "A and B counted to the edge");
    } else {
        UC_LOG_I("PIOSYNC|in step: A {} turns, B {}", *s.a, *s.b);
        judge(*s.a == *s.b, "started in step: A and B counted the same");
    }

    // (2) for contrast: started one after the other
    stopAndRestart<A, B>();
    A::setEnabled(true);
    B::setEnabled(true);
    auto const t = edge();
    if(t.a && t.b) {
        UC_LOG_I("PIOSYNC|one after the other: A {} turns, B {} - A ran {} turns longer",
                 *t.a,
                 *t.b,
                 static_cast<std::int32_t>(*t.a - *t.b));
    }
    stopAndRestart<A, B>();
}

// the eight samples of a sampler's own edge, sample 1 in bit 0
template<typename Sm>
std::optional<std::uint32_t> samplesOf() {
    stopAndRestart<Sm>();
    Sm::setEnabled(true);
    auto const v = popWithin<Sm>();
    Sm::setEnabled(false);
    if(!v) { return std::nullopt; }
    return *v >> (32U - SampleOwnEdge::samples);
}

void bypass() {
    auto const s = samplesOf<S>();
    auto const y = samplesOf<Y>();
    if(!s || !y) {
        judge(false, "S and Y sampled their edges");
        return;
    }
    // sample k is high from the first one that sees the edge on: the count of low samples is the latency
    auto const lowS = static_cast<unsigned>(std::countr_zero(*s));
    auto const lowY = static_cast<unsigned>(std::countr_zero(*y));
    UC_LOG_I(
      "PIOSYNC|own edge: S (synchronised) samples {:#04x}, {} low; Y (bypassed) {:#04x}, {} low",
      *s,
      lowS,
      *y,
      lowY);
    judge(lowS == lowY + 2, "the bypassed synchroniser: Y saw its edge two cycles earlier than S");
}

void drain() {
    // a stopped machine: three words wait in its TX FIFO
    D::setEnabled(false);
    D::clearFifos();
    bool const queued
      = D::tryPush(0xC0DE'0001U) && D::tryPush(0xC0DE'0002U) && D::tryPush(0xC0DE'0003U);
    judge(queued && D::txLevel() == 3, "three words in the stopped machine's TX FIFO");
    D::drainTxFifo();
    judge(D::txEmpty(), "drainTxFifo emptied it through the machine");
    // the OSR holds the last word pulled
    (void)D::execWait(movIsrOsr);
    (void)D::execWait(pushNoWait);
    auto const last = popWithin<D>();
    judge(last && *last == 0xC0DE'0003U, "the OSR holds the last word");
}

#ifdef KVASIR_CHIP_RP2350
// polls until the predicate holds, bounded
bool within(auto f) {
    for(std::uint32_t n = 0; n < 100'000; ++n) {
        if(f()) { return true; }
    }
    return false;
}

void registers() {
    // status: the machine writes, the processor reads
    constexpr std::uint32_t word = 0x1234'5678U;
    Status::push(word);
    judge(within([] { return Status::rxEntry<1>() == ~word; }),
          "txput: rxEntry<1>() reads what the machine wrote (~0x12345678)");

    // control: the processor writes, the machine reads
    Control::setRxEntry<2>(5);
    judge(within([] { return (Control::irqFlags() & 1U) != 0; }),
          "txget: setRxEntry<2>(5) - the machine read it, IRQ flag 0 set");
    Control::setRxEntry<2>(0);
    judge(within([] { return (Control::irqFlags() & 1U) == 0; }),
          "txget: setRxEntry<2>(0) - the machine read it, IRQ flag 0 clear");
}
#endif
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "182_pio_lockstep: PIO0 SM0/1 count to an edge on GPIO{}, SM2/3 sample their own edge on "
      "GPIO{} "
      "(synchronised) / GPIO{} (bypassed), PIO1 SM2 drains",
      Kvasir::Io::pinNumber(HW::PinEdge{}),
      Kvasir::Io::pinNumber(HW::PinSync{}),
      Kvasir::Io::pinNumber(HW::PinBypass{}));

    HW::Every<Clock> tick{1s};
    while(true) {
        if(tick.due()) {
            apply(toggle(HW::Pin::led{}));
            lockstep();
            bypass();
            drain();
#ifdef KVASIR_CHIP_RP2350
            registers();
#endif
            UC_LOG_I("PIOSYNC|DONE|ok={}|fail={}", ok, fail);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
