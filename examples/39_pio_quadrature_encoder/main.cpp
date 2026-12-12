// 39_pio_quadrature_encoder: a rotary encoder decoded by a PIO state machine that keeps
// the absolute step count in one of its registers and pushes it continuously. The loop
// reads the latest count ten times a second and logs position and delta when they change.
// Zero CPU time per step, any step rate. pico-examples' pio/quadrature_encoder; compare
// 20_encoder_menu, where the same encoder is decoded in a GPIO interrupt.
//
// What it shows
//   - a program that must load at offset 0 (`.origin 0`): its first 16 instructions are a
//     jump table indexed by `mov pc, isr`; ProgramOffset = 0 in the config, and the
//     instruction slots are checked against every other program on the instance
//   - inPins as a range: A and B on two consecutive GPIOs, `in pins, 2`
//   - inPullUp for the two switch contacts, inShiftRight = false (the table index is built
//     by shifting left)
//   - reading the newest word of a FIFO the program fills with `push noblock`: drain
//     rxLevel() words and take the next one, which cannot be stale; the wait for it is
//     bounded by the program's own push rate (SampleRate, from clk_sys, the divider and
//     the loop's cycle count), so a stopped machine returns the last count, not never
//   - the count is a 32-bit two's complement value: the delta is taken in unsigned
//     arithmetic and cast back, which is right across a wrap and not signed overflow
#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Rollover.hpp>

// pico-examples' quadrature_encoder, built by the compiler (chip_rp_common pio/Asm.hpp): the machine
// keeps the absolute step count in Y and pushes it at every turn of its loop. The first 16
// instructions are a jump table indexed by the previous and the current state of the two pins
// (`mov pc, isr`), so the program must load at offset 0. One turn of the loop is CyclesPerLoop
// state-machine cycles: the sampling rate is clk_sys / clock divider / CyclesPerLoop.
struct EncoderProgram : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.origin(0);
    // The jump table, indexed by [previous state][current state] of pins A,B; an invalid move
    // does nothing. Its last two slots, 11 -> 10 and 11 -> 11, are not jmps: they fall into
    // `decrement` and `update` below, which sit exactly there.
    constexpr char const* table[14] = {"update",
                                       "decrement",
                                       "increment",
                                       "update",   // 00 -> 00 01 10 11 (invalid)
                                       "increment",
                                       "update",
                                       "update",
                                       "decrement",   // 01 -> 00 01 10 (invalid) 11
                                       "decrement",
                                       "update",
                                       "update",
                                       "increment",   // 10 -> 00 01 (invalid) 10 11
                                       "update",
                                       "increment"};   // 11 -> 00 (invalid) 01
    for(auto const* target : table) { a.jmp(target); }
    a.label("decrement");          // 11 -> 10
    a.jmp(Cond::yDec, "update");   // a pure decrement: the target is the next instruction
    a.wrapTarget();
    a.label("update");   // 11 -> 11
    a.mov(MovDst::isr, MovSrc::y);
    a.push(false, false);   // push noblock
    a.label("sample_pins");
    a.out(Out::isr, 2);   // the previous state (from the OSR) ...
    a.in(In::pins, 2);    // ... and the current one make the table index
    a.mov(MovDst::osr, MovSrc::isr);
    a.mov(MovDst::pc, MovSrc::isr);
    a.label("increment");
    a.mov(MovDst::y, MovSrc::y, MovOp::invert);
    a.jmp(Cond::yDec, "increment_cont");
    a.label("increment_cont");
    a.mov(MovDst::y, MovSrc::y, MovOp::invert);
    a.wrap();
})> {
    static constexpr int cyclesPerLoop = 10;
};

static_assert(EncoderProgram::offset("decrement") == 14 && EncoderProgram::offset("update") == 15,
              "the jump table is 16 slots: 14 jmps, then `decrement` and `update` as the last two");

using namespace std::chrono_literals;

namespace HW {
struct EncoderSmConfig {
    static constexpr auto clockSpeed    = HW::clockSpeedValue;
    static constexpr auto pioInstance   = 0;
    static constexpr auto smInstance    = 0;
    static constexpr auto programOffset = 0;   // the jump table
    static constexpr auto inPins        = brigand::list<Pin::enc_a, Pin::enc_b>{};
    static constexpr bool inPullUp      = true;
    static constexpr bool inShiftRight  = false;
    // clk_sys / 100: SampleRate below says what that samples at - far above any hand-turned
    // or motor encoder's step rate, and it costs less power than running flat out.
    static constexpr double clockDiv = 100.0;
};
}   // namespace HW

using Clock     = HW::SystickClock;
using EncoderSm = Kvasir::Pio::StateMachine<EncoderProgram, HW::EncoderSmConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         EncoderSm>;

namespace {
// One turn of the program's loop (EncoderProgram: update, the table jump and the
// longest branch, increment) is ten machine cycles at most, so the machine samples the
// pins and pushes the count at least this often. The program exports the figure
// (`.define public CyclesPerLoop`), the way uart_tx/uart_rx export CyclesPerBit.
constexpr std::uint32_t cyclesPerLoop = EncoderProgram::cyclesPerLoop;
constexpr auto          sampleRate
  = static_cast<std::uint32_t>(HW::clockSpeedValue / HW::EncoderSmConfig::clockDiv / cyclesPerLoop);
constexpr auto samplePeriod = std::chrono::duration_cast<Clock::duration>(
  std::chrono::nanoseconds{1'000'000'000 / sampleRate});

// How long readCount() waits for a push after draining the FIFO: a few sample periods, so
// the one that comes is current, and a machine that has stopped is noticed rather than
// spun on.
constexpr auto readWait = samplePeriod * 8;
static_assert(readWait > Clock::duration::zero(),
              "the read wait must be a whole clock tick");

// The count the machine last pushed. The FIFO holds up to four older values; whatever is
// pushed after they are drained is current. If nothing comes within ReadWait, `fallback`.
std::int32_t readCount(std::int32_t fallback) {
    auto const stale = EncoderSm::rxLevel();
    for(unsigned i = 0; i < stale; ++i) { (void)EncoderSm::tryPop(); }
    auto const deadline = Clock::now() + readWait;
    while(Clock::now() < deadline) {
        if(auto const v = EncoderSm::tryPop()) { return static_cast<std::int32_t>(*v); }
    }
    return fallback;
}

// `now - last` on the signed counts would be undefined behaviour across a wrap (the
// sanitize variant traps it); the distance of their unsigned images (Kvasir::Rollover) is
// defined and right across the wrap.
constexpr std::int32_t stepsBetween(std::int32_t now,
                                    std::int32_t last) {
    return Kvasir::Rollover{static_cast<std::uint32_t>(now)}
         - Kvasir::Rollover{static_cast<std::uint32_t>(last)};
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "39_pio_quadrature_encoder: PIO0 SM0 decodes A/B on GPIO{}/{} at clk_sys/{}, "
      "{} samples/s",
      Kvasir::Io::pinNumber(HW::Pin::enc_a{}),
      Kvasir::Io::pinNumber(HW::Pin::enc_b{}),
      HW::EncoderSmConfig::clockDiv,
      sampleRate);

    constexpr auto   period = 100ms;
    HW::Every<Clock> tick{period};
    std::int32_t     last      = 0;
    std::int32_t     lastDelta = 0;

    while(true) {
        if(tick.due()) {
            auto const now   = readCount(last);
            auto const delta = stepsBetween(now, last);
            last             = now;
            // A line while it moves, and one more when it stops.
            if(delta != 0 || lastDelta != 0) {
                if(delta != 0) { apply(toggle(HW::Pin::led{})); }
                UC_LOG_I("position {}, delta {}", now, delta);
            }
            lastDelta = delta;
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
