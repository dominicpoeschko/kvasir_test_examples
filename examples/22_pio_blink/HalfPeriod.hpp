#pragma once
// The half period of the blink program (BlinkProgram.hpp) in state-machine cycles: for 22_pio_blink, and for
// 76_ws2812_gpio37, which runs the same program on a second machine and includes this by
// relative path.
//
// The program toggles its `set` pin once per X + LoopOverhead cycles on average, X being
// the word in the TX FIFO. Exactly: the on-time is X + 3 cycles (`set pins, 1`, the
// countdown's X + 1, `mov y, x`) and the off-time X + 5 (`set pins, 0`, the countdown,
// `pull`, `out`, `mov`), so one period is 2 X + 8 cycles and the duty is off by two cycles
// per period - a part in ten million at 1 Hz. LoopOverhead is the per-half-period average,
// and a blink at f Hz wants X = clk / (2 f) - LoopOverhead.
#include "BlinkProgram.hpp"
#include "Board.hpp"

#include <cstdint>

namespace pioblink {

inline constexpr std::uint32_t loopOverhead = 4;

// The overhead checked against the program itself: one period runs every instruction once
// and each of the two `jmp y--` countdowns X more times, so it is 2 X + Instructions.size()
// cycles, and that equals 2 (X + LoopOverhead) only while the program is that long. An
// instruction added to the program fails here, not in a period that is quietly off.
static_assert(2 * loopOverhead == BlinkProgram::instructions.size(),
              HW::msg("the blink program is ",
                      BlinkProgram::instructions.size(),
                      " instructions, so one period is 2 X + that many cycles and "
                      "LoopOverhead must be half of it, not ",
                      loopOverhead));

/// Whether a rate leaves room for the overhead (clockDiv 1). Below this the subtraction in
/// halfPeriodCycles() would wrap to four billion cycles; a table of rates asserts it.
constexpr bool rateFits(std::uint32_t hz) { return HW::clockSpeedValue / (2U * hz) > loopOverhead; }

/// The word to push for a blink at `hz` with the machine at clockDiv 1 (one cycle per
/// system clock).
constexpr std::uint32_t halfPeriodCycles(std::uint32_t hz) {
    return HW::clockSpeedValue / (2U * hz) - loopOverhead;
}

}   // namespace pioblink
