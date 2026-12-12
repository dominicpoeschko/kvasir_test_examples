// 92_pio_foreign_pad: a PIO state machine counts the edges of a clock that another peripheral
// drives out of the same pin. GPOUT0 puts clk_sys / 10 on the board's clock output pin (as in
// 42); a state machine maps that pin as its `in` pin but leaves the pad to the clock block, and
// counts rising edges for a gate timed by the TIMER. Every second it checks the count against
// the GPOUT's rate, then switches the GPOUT off and checks the count is zero. No wiring.
//
// What it shows
//   - `foreignPads` in a StateMachine config (chip/rp_common/PioStateMachine.hpp): the machine
//     reads the pin but writes neither its function, nor its pull, nor its direction. A PIO sees
//     every pad's input whatever the pad's function (RP2350 datasheet 9.4, RP2040 2.19.2), so the
//     pad stays GPOUT and the PIO still counts it
//   - the pin as a Startup resource: Clocks::Output configures the pad and so provides it, the
//     state machine only claims it - without ClockOut in the Startup list the build fails
//     (Unprovided), and without foreignPads too (DoubleProvide: both would configure the pad)
//   - a gated counter in three instructions (`wait 0 pin`, `wait 1 pin`, `jmp x--`), read out of
//     band: `mov isr, ~x` and `push` through execWait()
//   - the pad's FUNCSEL read back at run time: still the GPOUT function after the PIO started
#include "AssertMessage.hpp"
#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/ClockOutput.hpp>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

namespace {
constexpr unsigned divisor = 10;      // clk_sys / 10: 15 MHz at 150 MHz, 12.5 MHz on an RP2040
constexpr auto     gate    = 100ms;   // how long one count runs
}   // namespace

using Clock    = HW::TimerClock;     // 1 us ticks from the crystal, the gate's ruler
using Systick  = HW::SystickClock;   // the log's clock (HW::LogClock): listed so it runs
using ClockOut = Kvasir::Clocks::Output<HW::Pin::clk_out, Kvasir::Clocks::Source::clkSys, divisor>;

constexpr std::uint32_t outputHz
  = ClockOut::outputHz(static_cast<std::uint32_t>(HW::clockSpeedValue));

// X counts down once per rising edge; it starts at ~0, so ~X is the number of edges.
struct EdgeCounter : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.label("edge");
    a.wait(0, Wait::pin, 0);
    a.wait(1, Wait::pin, 0);
    a.jmp(Cond::xDec, "edge");
})> {
    // one period of the input needs the three instructions at full speed
    static constexpr unsigned cyclesPerEdge = 3;
};

// One input period takes the program at least CyclesPerEdge cycles; keep a factor two of margin
// for the high/low split of the GPOUT's period.
static_assert(divisor >= 2 * EdgeCounter::cyclesPerEdge,
              HW::msg("the PIO counts at most one edge per ",
                      EdgeCounter::cyclesPerEdge,
                      " cycles; clk_sys / ",
                      divisor,
                      " is too fast with margin"));

namespace HW {
struct CounterSmConfig {
    static constexpr auto clockSpeed  = HW::clockSpeedValue;
    static constexpr auto pioInstance = 0;
    static constexpr auto smInstance  = 0;
    static constexpr auto inPins      = brigand::list<Pin::clk_out>{};
    // the pad is ClockOut's: the machine reads it and leaves function, pull and direction alone
    static constexpr auto foreignPads  = brigand::list<Pin::clk_out>{};
    static constexpr bool startEnabled = false;   // each count starts it itself
};
}   // namespace HW

using Counter = Kvasir::Pio::StateMachine<EdgeCounter, HW::CounterSmConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Systick,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         ClockOut,
                                         Counter>;

namespace {
using Kvasir::Pio::MovDst;
using Kvasir::Pio::MovOp;
using Kvasir::Pio::MovSrc;
namespace Enc = Kvasir::Pio::Enc;

struct Count {
    std::uint32_t edges;
    std::uint64_t us;   // how long the machine ran, by the TIMER
};

// Run the machine for one gate and read X out of band.
Count countEdges() {
    Counter::setEnabled(false);
    Counter::restart();
    Counter::clearFifos();
    Counter::execWait(Enc::mov(static_cast<unsigned>(MovDst::x),
                               static_cast<unsigned>(MovOp::invert),
                               static_cast<unsigned>(MovSrc::null)));   // X = ~0

    auto const start = Clock::now();
    Counter::setEnabled(true);
    while(Clock::now() - start < gate) {}
    Counter::setEnabled(false);
    auto const ran = Clock::now() - start;

    Counter::execWait(Enc::mov(static_cast<unsigned>(MovDst::isr),
                               static_cast<unsigned>(MovOp::invert),
                               static_cast<unsigned>(MovSrc::x)));   // ISR = ~X
    Counter::execWait(Enc::push(false, false));                      // push noblock
    return {Counter::pop(),
            static_cast<std::uint64_t>(
              std::chrono::duration_cast<std::chrono::microseconds>(ran).count())};
}

// The pad's function select, read back: the GPOUT function if nobody took the pad.
unsigned padFunction() {
    constexpr int n = Kvasir::Io::pinNumber(HW::Pin::clk_out{});
    using Ctrl      = Kvasir::Peripheral::IO_BANK0::Registers<>::GPIO<n>::CTRL;
    return static_cast<unsigned>(get<0>(apply(read(Ctrl::funcsel))));
}

constexpr unsigned gpoutFunction
  = static_cast<unsigned>(Kvasir::PinConfig::gpoutFunction(Kvasir::Chip::part));
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("92_pio_foreign_pad: GPOUT{} on GPIO{} at {} Hz, counted by PIO{} SM{} for {}",
             ClockOut::gpout,
             ClockOut::pinNumber,
             outputHz,
             HW::CounterSmConfig::pioInstance,
             HW::CounterSmConfig::smInstance,
             gate);

    HW::Every<Clock> tick{1s, Clock::now() + 1s};
    std::uint32_t    ok     = 0;
    std::uint32_t    failed = 0;
    bool             on     = true;

    while(true) {
        if(tick.due()) {
            auto const state = on ? std::string_view{"on"} : std::string_view{"off"};
            auto const fn    = padFunction();
            auto const c     = countEdges();
            // The gate's start and end are each read within a microsecond of the enable
            // write, so the count may miss up to two microseconds' worth of edges, plus one
            // edge either way for where the wait picked the phase up.
            auto const expected = on ? outputHz * c.us / 1'000'000U : 0U;
            auto const slack    = on ? outputHz * 2U / 1'000'000U + 1U : 0U;
            auto const diff     = c.edges > expected ? c.edges - expected : expected - c.edges;
            bool const good     = fn == gpoutFunction && diff <= slack;
            (good ? ok : failed) += 1;
            if(good) {
                UC_LOG_I("FOREIGN|CHECK|gpout {}|funcsel {}|{} edges in {} us|expected {}+-{}|ok",
                         state,
                         fn,
                         c.edges,
                         c.us,
                         expected,
                         slack);
            } else {
                UC_LOG_E(
                  "FOREIGN|CHECK|gpout {}|funcsel {} (want {})|{} edges in {} us|expected "
                  "{}+-{}|FAIL",
                  state,
                  fn,
                  gpoutFunction,
                  c.edges,
                  c.us,
                  expected,
                  slack);
            }
            UC_LOG_I("FOREIGN|DONE|ok={}|failed={}", ok, failed);

            on = !on;
            ClockOut::setEnabled(on);
            if(on) {
                apply(set(HW::Pin::led{}));
            } else {
                apply(clear(HW::Pin::led{}));
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
