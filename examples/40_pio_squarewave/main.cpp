// 40_pio_squarewave: one four-instruction program, four state machines. Each runs the same
// square-wave program on its own pin with its own clock divider, so four frequencies come
// out of one copy of the program in the instance's instruction memory. pico-examples'
// pio/squarewave, times four.
//
// What it shows
//   - a program shared by several state machines: every StateMachine on the same Program
//     at the same offset provides the same instruction slots (tagged with the program's
//     identity), which Startup merges instead of refusing; a *different* program on those
//     slots would still be a build error (chip/rp_common/PIO.hpp)
//   - the 16.8 fixed-point divider from a double per machine, as a floating-point template
//     argument: 2.5, 5, 10, 20; the resulting frequencies are a constexpr table with
//     static_asserts, not arithmetic in a log line
//   - `set pindirs` inside the program: the pin direction is the program's business here,
//     the driver only maps the pin
//   - all four machines started from the one Startup list; setEnabled() per machine after,
//     picked out of the machines' pack by C++26 pack indexing (`Sms...[I]`), no tuple
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <utility>

using namespace std::chrono_literals;

namespace HW {
// The divider is a double template argument (C++20): 2.5 is written as 2.5.
template<unsigned Sm, typename Pin, double Div>
struct SquareSmConfig {
    static constexpr auto   clockSpeed  = HW::clockSpeedValue;
    static constexpr auto   pioInstance = 0;
    static constexpr auto   smInstance  = Sm;
    static constexpr auto   setPins     = brigand::list<Pin>{};
    static constexpr double clockDiv    = Div;
};
}   // namespace HW

using Clock = HW::SystickClock;

// pico-examples' squarewave, built by the compiler (chip_rp_common pio/Asm.hpp): four cycles per
// period on the `set` pin.
struct SquareProgram : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.set(Set::pindirs, 1);   // the pin is an output
    a.label("again");
    a.set(Set::pins, 1).delay(1);   // high for two cycles
    a.set(Set::pins, 0);            // low
    a.jmp("again");                 // one more cycle
})> {};

using Sm0 = Kvasir::Pio::StateMachine<SquareProgram, HW::SquareSmConfig<0, HW::Pin::pio_out0, 2.5>>;
using Sm1 = Kvasir::Pio::StateMachine<SquareProgram, HW::SquareSmConfig<1, HW::Pin::pio_out1, 5.0>>;
using Sm2
  = Kvasir::Pio::StateMachine<SquareProgram, HW::SquareSmConfig<2, HW::Pin::pio_out2, 10.0>>;
using Sm3
  = Kvasir::Pio::StateMachine<SquareProgram, HW::SquareSmConfig<3, HW::Pin::pio_out3, 20.0>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Sm0,
                                         Sm1,
                                         Sm2,
                                         Sm3>;

namespace {
// The program's period is four state-machine cycles.
constexpr std::uint32_t cyclesPerPeriod = 4;

constexpr std::uint32_t hzAt(double div) {
    return static_cast<std::uint32_t>(HW::clockSpeedValue / (div * cyclesPerPeriod));
}

// Every divider must be one the 16.8 register can hold exactly: at least 1, below 65536,
// in 1/256 steps.
constexpr bool fits16p8(double div) {
    auto const scaled = div * 256.0;
    auto const whole  = static_cast<double>(static_cast<std::uint32_t>(scaled));
    return div >= 1.0 && div < 65536.0 && scaled - whole < 1e-9;
}

// The machines as a pack: anything that has to reach "machine number n" at runtime, or
// every machine's config at compile time, works on this instead of switching on n by hand.
// `Sms...[I]` is C++26 pack indexing: the I-th type of the pack, no tuple in between.
template<typename... Sms>
struct Machines {
    static constexpr std::size_t count = sizeof...(Sms);

    /// Each machine's output frequency, from its config, at compile time.
    static constexpr std::array<std::uint32_t, count> hz{hzAt(Sms::Config::clockDiv)...};

    static_assert((fits16p8(Sms::Config::clockDiv) && ...),
                  "a clock divider must be representable in 16.8 fixed point");

    /// setEnabled() on machine `which`: a fold over the indices picks the one type.
    static void enable(std::size_t which,
                       bool        on) {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            ((I == which ? Sms...[I] ::setEnabled(on) : void()), ...);
        }(std::make_index_sequence<count>{});
    }
};

using Squares = Machines<Sm0, Sm1, Sm2, Sm3>;

// The dividers double from one machine to the next, so the frequencies halve: clk_sys / 10,
// / 20, / 40, / 80 (15 MHz, 7.5, 3.75, 1.875 at 150 MHz).
constexpr auto clkSys = static_cast<std::uint32_t>(HW::clockSpeedValue);
static_assert(Squares::hz[0] == clkSys / 10 && Squares::hz[1] == clkSys / 20
              && Squares::hz[2] == clkSys / 40 && Squares::hz[3] == clkSys / 80);

// Every three seconds one machine pauses for a second, to show the enables are per
// machine while the program is shared.
constexpr auto period   = 3s;
constexpr auto pauseFor = 1s;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("40_pio_squarewave: one {}-instruction program at offset {} on PIO0 SM0..SM{}",
             SquareProgram::instructions.size(),
             Sm0::offset,
             Squares::count - 1);
    UC_LOG_I("SM0 {} Hz, SM1 {} Hz, SM2 {} Hz, SM3 {} Hz",
             Squares::hz[0],
             Squares::hz[1],
             Squares::hz[2],
             Squares::hz[3]);

    HW::Every<Clock> tick{period};
    std::size_t      which = 0;

    while(true) {
        if(tick.due()) {
            UC_LOG_I("SM{} paused for {}", which, pauseFor);
            Squares::enable(which, false);
            apply(set(HW::Pin::led{}));
            // A second of waiting, with the stack check kept running through it.
            auto const until = Clock::now() + pauseFor;
            while(Clock::now() < until) {
                StackProtector::turn();
                Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: degraded-boot switch-up
            }
            Squares::enable(which, true);
            apply(clear(HW::Pin::led{}));
            which = (which + 1) % Squares::count;
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
