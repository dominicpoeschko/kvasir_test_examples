#pragma once
// The blink program, built by the compiler (chip_rp_common pio/Asm.hpp). 76_ws2812_gpio37 runs it too.
#include <chip/rp_common/pio/Asm.hpp>

// Toggles the `set` pin with a half period of (X + 4) state-machine cycles on average. X is the
// last word pushed into the TX FIFO: `pull noblock` takes a new one when there is one and
// otherwise refills the OSR from X, so the period can be changed at any time and stays put
// otherwise. (pico-examples' pio_blink, plus the noblock refill so the rate is live.)
//
// Cycle by cycle: the on-time is X + 3 (set, the countdown's X + 1, mov), the off-time X + 5
// (set, the countdown, pull, out, mov): one period is 2 X + 8 = every instruction once plus the
// two countdowns, and the duty is off by two cycles. HalfPeriod.hpp holds the 4 and asserts it
// against the instruction count.
struct BlinkProgram : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.wrapTarget();
    a.pull(false, false);   // pull noblock: OSR = FIFO word, or X when the FIFO is empty
    a.out(Out::x, 32);      // X = the half period
    a.mov(MovDst::y, MovSrc::x);
    a.set(Set::pins, 1);   // on
    a.label("lp1");
    a.jmp(Cond::yDec, "lp1");   // y + 1 cycles
    a.mov(MovDst::y, MovSrc::x);
    a.set(Set::pins, 0);   // off
    a.label("lp2");
    a.jmp(Cond::yDec, "lp2");
    a.wrap();
})> {};
