// 22_pio_blink: a PIO state machine blinks the LED on its own; the CPU only pushes a new
// half period into the machine's FIFO every three seconds. pico-examples' pio_blink, on the
// chip layer's generic state-machine driver.
//
// What it shows
//   - a PIO program of your own (BlinkProgram.hpp next to this file), written with the
//     compiler's PIO assembler (chip/rp_common/pio/Asm.hpp) into a type with the
//     instructions and the wrap points - no build step
//   - Kvasir::Pio::StateMachine<Program, Config> (chip/rp_common/PioStateMachine.hpp): the
//     Startup list loads the program, maps the pins (`setPins` here), sets the divider and
//     the shift registers, sets pin directions and starts the machine. Two machines on one
//     program slot, or two programs overlapping in instruction memory, are build errors.
//   - the FIFO as the interface: tryPush() from the loop, `pull noblock` in the program; a
//     push the FIFO refuses is retried on the next turn, the rate is never skipped
//   - what a PIO is for: the timing is exact to the cycle and costs the CPU nothing; the
//     program's cycle count is a build-time fact (HalfPeriod.hpp checks the loop overhead
//     against the program's length)
#include "BlinkProgram.hpp"
#include "Board.hpp"
#include "HalfPeriod.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

namespace HW {
// The LED pin belongs to the state machine (its `set pins` mapping), so it is not here.
struct PinConfig : PinConfigBase {};

struct BlinkSmConfig {
    static constexpr auto clockSpeed  = HW::clockSpeedValue;   // the PIO counts clk_sys
    static constexpr auto pioInstance = 0;
    static constexpr auto smInstance  = 0;
    static constexpr auto setPins     = brigand::list<Pin::led>{};
    static constexpr auto clockDiv    = 1.0;   // one state-machine cycle per system clock
};
}   // namespace HW

using Clock   = HW::SystickClock;
using BlinkSm = Kvasir::Pio::StateMachine<BlinkProgram, HW::BlinkSmConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         BlinkSm>;

namespace {
// The blink rates the loop cycles through, in Hz, and how long each one stays.
constexpr std::array<std::uint32_t, 4> rates{1, 2, 5, 10};
constexpr auto                         changeEvery = 3s;

// A rate so high that the countdown would go negative wraps the subtraction in
// halfPeriodCycles() to four billion cycles; the table below is built at compile time, so
// that is a build error here.
static_assert(std::ranges::all_of(rates,
                                  pioblink::rateFits),
              "a blink rate is too fast for the program's loop overhead");

// The word for each rate, computed once: the loop only indexes.
constexpr auto halfPeriods = [] {
    std::array<std::uint32_t, rates.size()> t{};
    std::ranges::transform(rates, t.begin(), pioblink::halfPeriodCycles);
    return t;
}();
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "22_pio_blink: PIO0 SM0 runs the blink program ({} instructions at offset {}) on the LED pin",
      BlinkProgram::instructions.size(),
      BlinkSm::offset);

    HW::Every<Clock> change{changeEvery};
    std::size_t      which = 0;
    bool             retry = false;   // the last push was refused: same rate, next turn

    while(true) {
        // One word into the TX FIFO; the program's `pull noblock` takes it at the start
        // of its next period. The FIFO is four deep and the machine consumes one word
        // per period, so it cannot fill up at these intervals - but if it ever did, the
        // rate is not skipped: the same word goes again on the next turn.
        if(change.due() || retry) {
            auto const hz     = rates[which];
            auto const cycles = halfPeriods[which];
            if(BlinkSm::tryPush(cycles)) {
                UC_LOG_I("blink at {} Hz for {}: half period {} cycles", hz, changeEvery, cycles);
                which = (which + 1) % rates.size();
                retry = false;
            } else {
                if(!retry) { UC_LOG_W("TX FIFO full, retrying"); }
                retry = true;
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
