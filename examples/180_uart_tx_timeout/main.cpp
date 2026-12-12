// 180_uart_tx_timeout: a UART transmit whose DMA completion never comes is given up after its timeout, the DMA and
// the UART are set up again, and the next frame goes out. Five ways to lose the completion, each forced on purpose
// in the middle of a 64-byte frame: the channel aborted behind the driver's back, the UART block reset under the
// transfer (its TX request stops, the channel stalls), UARTCR.TXE or UARTDMACR.TXDMAE cleared with the UART left
// enabled, the DMA block held in reset (the channel and its interrupt enable gone). A completion interrupt that is no
// completion ends nothing, and a UART that stopped receiving is set up again by receive(). Judges itself: one line per
// check, then UARTTO|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::UART::UartBehavior<Config, Clock, Dma, channel, priority, RxBufferSize> (chip/rp_common/UART.hpp): the
//     clock is a required argument and times each transmit's deadline, twice its time on the wire plus 1 ms
//     (Uart::txTimeout(n))
//   - operationState() says `ongoing` until that deadline, then the transfer is given up: the DMA set up again if it
//     was reset (DmaBase::setUpAgainIfReset), the channel aborted, the UART set up again as at startup if it was
//     reset (UARTCR.UARTEN reads 0) or its transmit side switched off (TXE, TXDMAE: left so, every later frame would
//     time out too); `failed` from then on until the next send(), Uart::txTimeouts() counting each
//   - a completion interrupt forced in the middle of a frame (common/ForcedCompletion.hpp: INTF0 for ~10 us): the
//     callback ends the transfer only when the channel is done with it, so the frame stays `ongoing` and goes out whole
//   - the receive side: the UART reset while nothing is sent (its receive interrupts gone, nothing would notice):
//     receive() with nothing queued finds it and sets it up again, one empty optional for it, Uart::rxRepairs()
//   - one side's repair counted by the other: the give-up that sets a reset UART up again owes the reader its loss
//     (rxRepairs() + 1, one empty optional after what was queued before); a reset receive() repairs under a frame lets
//     the frame finish by its completion, but `failed` and counted - the TX FIFO's characters went with the reset
//   - after each fault the next send() completes by its DMA interrupt, not by the timeout, and on the Feather the
//     frame comes back byte for byte over the GPIO0 -> GPIO1 jumper: baud rate, format and receive interrupt are back
#include "Board.hpp"
#include "ForcedCompletion.hpp"
#include "Units.hpp"

#include <array>
#include <chip/rp_common/UART.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace HW {
struct UartConfig {
    static constexpr auto clockSpeed = clockSpeedValue;

    static constexpr auto instance      = Board::uartInstance;
    static constexpr auto txPinLocation = Pin::uart_tx{};
    static constexpr auto rxPinLocation = Pin::uart_rx{};
    static constexpr auto baudRate      = 115'200;
    static constexpr auto dataBits      = Kvasir::Hal::Uart::DataBits::bits8;
    static constexpr auto parity        = Kvasir::Hal::Uart::Parity::none;
    static constexpr auto stopBits      = Kvasir::Hal::Uart::StopBits::stop1;
    static constexpr auto isrPriority   = 3;
};
}   // namespace HW

// ch0: the UART; ch1: the forced completion's pulse channel
struct DmaConfig {
    static constexpr auto numberOfChannels     = 2;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma  = Kvasir::DMA::DmaBase<DmaConfig>;
using Uart = Kvasir::UART::
  UartBehavior<HW::UartConfig, Clock, Dma, Dma::Channel::ch0, Dma::Priority::low, 64>;
using Pulse = HW::ForcedCompletion<Dma, Dma::Channel::ch1>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Uart>;

// The Pico on the bench has no TX -> RX jumper; the Feather has one (kvasir-chip-rp notes).
#ifdef KVASIR_CHIP_RP2040
inline constexpr bool loopbackWired = false;
#else
inline constexpr bool loopbackWired = true;
#endif

namespace {
using State = Uart::OperationState;

constexpr std::size_t longSize     = 64;   // the frame a fault cuts: 5.6 ms on the wire
constexpr std::size_t shortSize    = 16;   // the frame after it
constexpr auto        longTimeout  = Uart::txTimeout(longSize);
constexpr auto        shortTimeout = Uart::txTimeout(shortSize);
// when the fault comes: inside the long frame, after the first 32 bytes went into the TX FIFO
constexpr auto cutAfter = 1ms;
// how late the give-up may come after the deadline: the tick in progress and this loop's poll
constexpr auto slack = 2ms;
static_assert(longTimeout == 12'111us,
              "64 bytes 8N1 at 115200 baud: twice 5555.6 us on the wire, plus 1 ms");
static_assert(cutAfter < HW::uartWireTime(longSize,
                                          HW::UartConfig::baudRate),
              "the fault comes in the frame");

std::array<std::byte, longSize>  longFrame{};
std::array<std::byte, shortSize> shortFrame{};

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("UARTTO|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

std::string_view nameOf(State s) {
    switch(s) {
    case State::succeeded: return "succeeded";
    case State::failed:    return "failed";
    case State::ongoing:   return "ongoing";
    }
    return "?";
}

std::int64_t microsOf(Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::microseconds>(d).count();
}

// What the receive queue holds now (a fault leaves framing errors and cut frames behind).
void drainReceived() {
    std::optional<std::byte> b;
    for(std::size_t n = 0; n != 1024 && Uart::receive(b); ++n) {}
}

/// The state once it has left `ongoing` (or `bound` passed), and how long that took from `start`.
Clock::duration settle(Clock::time_point start,
                       Clock::duration   bound) {
    while(Uart::operationState() == State::ongoing && Clock::now() - start < bound) {}
    return Clock::now() - start;
}

/// Collects bytes into `out` until it is full or `timeout` passes; a framing mark counts in `marks` (the jumper's
/// check: unused on a board without one).
[[maybe_unused]] std::size_t receiveFor(std::span<std::byte> out,
                                        Clock::duration      timeout,
                                        std::uint32_t&       marks) {
    auto const               end = Clock::now() + timeout;
    std::size_t              n   = 0;
    std::optional<std::byte> b;
    while(n < out.size() && Clock::now() < end) {
        if(!Uart::receive(b)) { continue; }
        if(b) {
            out[n++] = *b;
        } else {
            ++marks;
        }
    }
    return n;
}

/// A short frame after a fault: taken, done by its DMA completion well before its own timeout (no new timeout
/// counted), the transmitter idle after its wire time, and over the jumper it comes back byte for byte.
void nextFrameGoesOut(std::string_view after) {
    Clock::delay(2ms);   // what the fault left on the line has ended
    drainReceived();
    auto const before = Uart::txTimeouts();
    auto const start  = Clock::now();
    bool const taken  = Uart::send(shortFrame) == shortFrame.size();
    auto const took   = settle(start, shortTimeout + slack);
    auto const state  = Uart::operationState();
    auto const end    = Clock::now() + HW::uartWireTime(shortSize, HW::UartConfig::baudRate) + 1ms;
    while(!Uart::txIdle() && Clock::now() < end) {}
    bool good = taken && state == State::succeeded && Uart::txTimeouts() == before
             && took < shortTimeout && Uart::txIdle();
    if constexpr(loopbackWired) {
        std::array<std::byte, shortSize> back{};
        std::uint32_t                    marks = 0;
        auto const                       n
          = receiveFor(back, HW::uartWireTime(shortSize, HW::UartConfig::baudRate) + 5ms, marks);
        UC_LOG_I("UARTTO|after {}: {} of {} bytes back, {} marks", after, n, shortSize, marks);
        good = good && n == shortSize && back == shortFrame && marks == 0;
    }
    UC_LOG_I("UARTTO|after {}: next frame {} in {} us, tx timeouts {}",
             after,
             nameOf(state),
             microsOf(took),
             Uart::txTimeouts());
    judge(good,
          loopbackWired
            ? "the next frame goes out by its DMA completion and comes back over the jumper"
            : "the next frame goes out by its DMA completion (no jumper on this board)");
}

/// What receive() hands out until it has nothing more: the bytes, and the empty optionals among them.
struct Drained {
    std::uint32_t bytes{};
    std::uint32_t marks{};
};

Drained drainCounted() {
    Drained                  d{};
    std::optional<std::byte> b;
    for(std::size_t n = 0; n != 1024 && Uart::receive(b); ++n) { ++(b ? d.bytes : d.marks); }
    return d;
}

/// A 64-byte frame whose completion `fault` takes away 1 ms in: still `ongoing` before the deadline, given up at it,
/// `failed` until the next send, the `nth` timeout since boot; then the next frame. `rxDown`: the fault took the receive
/// side down too (a UART reset) - the give-up that sets the UART up again counts it in rxRepairs() and owes the reader
/// one empty optional, which receive() hands out after what was queued before.
template<typename Fault>
void loseCompletion(std::string_view how,
                    std::uint32_t    nth,
                    Fault            fault,
                    bool             rxDown = false) {
    drainReceived();
    auto const repairs = Uart::rxRepairs();
    auto const start   = Clock::now();
    bool const taken   = Uart::send(longFrame) == longFrame.size();
    Clock::delay(cutAfter);
    fault();
    bool const waits
      = Uart::operationState() == State::ongoing;   // before its deadline: the driver waits
    auto const took  = settle(start, longTimeout + 10ms);
    auto const state = Uart::operationState();
    UC_LOG_I("UARTTO|{}: {} after {} us (timeout {} us), tx timeouts {}",
             how,
             nameOf(state),
             microsOf(took),
             longTimeout.count(),
             Uart::txTimeouts());
    judge(taken && waits && took >= longTimeout && took <= longTimeout + slack
            && state == State::failed && Uart::txTimeouts() == nth,
          "given up at its deadline, failed, counted");
    // the transmitter then sends what its FIFO still held - up to 32 characters, 2.8 ms: after TXE was cleared the
    // FIFO stood full until the give-up set the UART up again
    auto const freeBy = Clock::now() + HW::uartWireTime(33, HW::UartConfig::baudRate) + 1ms;
    while(!Uart::txIdle() && Clock::now() < freeBy) {}
    judge(Uart::operationState() == State::failed && Uart::txIdle()
            && Uart::operationState() == State::failed,
          "failed stays until the next send, the transmitter is free once its FIFO is empty");
    // what the receive side owes the reader: one empty optional and one repair for a receive side the give-up set up
    // again, nothing for a fault of the transmit side alone (a byte cut by the fault may add a framing mark there)
    auto const d = drainCounted();
    UC_LOG_I("UARTTO|{}: rx repairs +{}, receive() {} bytes, {} empty optionals",
             how,
             Uart::rxRepairs() - repairs,
             d.bytes,
             d.marks);
    judge(rxDown ? Uart::rxRepairs() == repairs + 1 && d.marks >= 1 : Uart::rxRepairs() == repairs,
          rxDown
            ? "the receive side the give-up set up again: counted, an empty optional for the reader"
            : "a fault of the transmit side alone: no receive repair");
    nextFrameGoesOut(how);
}

/// The UART reset 1 ms into a 64-byte frame, and receive() finds it first: it sets the UART up again (one empty
/// optional, a repair), the frame goes on and ends by its own completion before the deadline - but the reset threw away
/// what the TX FIFO and the shift register held, so it ends `failed`, counted in txTimeouts() (the `nth`).
void resetRepairedByReceive(std::uint32_t nth) {
    drainReceived();
    auto const repairs = Uart::rxRepairs();
    auto const start   = Clock::now();
    bool const taken   = Uart::send(longFrame) == longFrame.size();
    Clock::delay(cutAfter);
    apply(set(Kvasir::Rp::Block<Uart::Regs>::reset));
    apply(clear(Kvasir::Rp::Block<Uart::Regs>::reset));
    std::optional<std::byte> b{std::byte{0}};
    bool const got  = Uart::receive(b);   // queued bytes first: up to the first empty optional
    bool       mark = got && !b;
    for(std::size_t n = 0; !mark && n != 64 && Uart::receive(b); ++n) { mark = !b; }
    auto const took  = settle(start, longTimeout + slack);
    auto const state = Uart::operationState();
    UC_LOG_I(
      "UARTTO|UART reset 1 ms into the frame, repaired by receive(): empty optional {}, rx repairs "
      "+{}, then {} "
      "after {} us (timeout {} us), tx timeouts {}",
      mark,
      Uart::rxRepairs() - repairs,
      nameOf(state),
      microsOf(took),
      longTimeout.count(),
      Uart::txTimeouts());
    judge(
      taken && mark && Uart::rxRepairs() == repairs + 1 && state == State::failed
        && took < longTimeout && Uart::txTimeouts() == nth,
      "a reset receive() repaired under a frame: it ends by its completion but failed, counted");
    auto const freeBy = Clock::now() + HW::uartWireTime(33, HW::UartConfig::baudRate) + 1ms;
    while(!Uart::txIdle() && Clock::now() < freeBy) {}
    nextFrameGoesOut("UART reset repaired by receive()");
}

/// A completion interrupt that is no completion, 1 ms into a 64-byte frame: the channel is not done with the transfer,
/// so the callback leaves it `ongoing`; it succeeds by its own completion, before its deadline, and comes back whole.
void forcedCompletion() {
    drainReceived();
    auto const before = Uart::txTimeouts();
    auto const start  = Clock::now();
    bool const taken  = Uart::send(longFrame) == longFrame.size();
    Clock::delay(cutAfter);
    bool const fired = Pulse::fire<Dma::Channel::ch0, Clock>();
    bool const still = Uart::operationState() == State::ongoing;
    auto const took  = settle(start, longTimeout + slack);
    auto const state = Uart::operationState();
    bool       good  = taken && fired && still && state == State::succeeded && took < longTimeout
                    && Uart::txTimeouts() == before;
    if constexpr(loopbackWired) {
        std::array<std::byte, longSize> back{};
        std::uint32_t                   marks = 0;
        auto const                      n
          = receiveFor(back, HW::uartWireTime(longSize, HW::UartConfig::baudRate) + 5ms, marks);
        UC_LOG_I("UARTTO|forced completion: {} of {} bytes back, {} marks", n, longSize, marks);
        good = good && n == longSize && back == longFrame && marks == 0;
    }
    UC_LOG_I(
      "UARTTO|forced completion {} us into the frame: fired {}, still ongoing {}, then {} after {} "
      "us, tx "
      "timeouts {}",
      microsOf(cutAfter),
      fired,
      still,
      nameOf(state),
      microsOf(took),
      Uart::txTimeouts());
    judge(good,
          "a forced completion ends nothing: the frame stays ongoing, succeeds by its own "
          "completion, whole");
}

/// The UART reset while nothing is sent: its receive interrupts are gone and no transmit timeout would notice.
/// receive() with nothing queued finds the receive side dead, sets the UART up again and hands out one empty optional
/// for it; the next frame comes back.
void receiveSideReset() {
    Clock::delay(2ms);
    drainReceived();
    auto const before = Uart::rxRepairs();
    apply(set(Kvasir::Rp::Block<Uart::Regs>::reset));
    apply(clear(Kvasir::Rp::Block<Uart::Regs>::reset));
    std::optional<std::byte> b{std::byte{0}};
    bool const               got = Uart::receive(b);
    bool const               up  = get<0>(apply(read(Uart::Regs::UARTCR::uarten))) != 0;
    UC_LOG_I("UARTTO|UART reset while idle: receive() {} {}, rx repairs {}, UARTEN {}",
             got,
             std::string_view{b ? "a byte" : "an empty optional"},
             Uart::rxRepairs(),
             up);
    judge(got && !b && Uart::rxRepairs() == before + 1 && up,
          "a UART reset while idle: receive() sets it up again, one empty optional, counted");
    nextFrameGoesOut("UART reset while idle");
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "180_uart_tx_timeout: a lost DMA completion given up, the UART and the DMA set up again");
    for(std::size_t i = 0; i != longFrame.size(); ++i) {
        longFrame[i] = std::byte(0x40U + (i & 0x1FU));
    }
    for(std::size_t i = 0; i != shortFrame.size(); ++i) { shortFrame[i] = std::byte(0xA0U + i); }
    UC_LOG_I(
      "UARTTO|timeout of a {}-byte frame: {} us ({} us on the wire, twice, + 1 ms), of {} bytes: "
      "{} us",
      longSize,
      longTimeout.count(),
      HW::uartWireTime(longSize, HW::UartConfig::baudRate).count(),
      shortSize,
      shortTimeout.count());

    // what an earlier image or the boot left in the receive queue
    Clock::delay(10ms);
    drainReceived();

    {   // a whole frame first: nothing lost, nothing counted
        auto const start = Clock::now();
        bool const taken = Uart::send(longFrame) == longFrame.size();
        auto const took  = settle(start, longTimeout + slack);
        judge(taken && Uart::operationState() == State::succeeded && Uart::txTimeouts() == 0
                && took < HW::uartWireTime(longSize, HW::UartConfig::baudRate),
              "a whole frame: succeeded by its DMA completion, no timeout");
        Clock::delay(HW::uartWireTime(longSize, HW::UartConfig::baudRate) + 2ms);
    }

    // 1. the channel aborted behind the driver's back: the callback slot cleared, the transfer stopped
    loseCompletion("channel aborted elsewhere", 1, [] {
        static_cast<void>(Dma::abort<Dma::Channel::ch0>());
    });

    // 2. the UART reset under the transfer (pulsed): its TX request stops, the channel stalls with bytes left; the
    //    block comes back with UARTEN 0 and the driver sets it up again - the receive side's loss owed to the reader
    loseCompletion(
      "UART block reset",
      2,
      [] {
          apply(set(Kvasir::Rp::Block<Uart::Regs>::reset));
          apply(clear(Kvasir::Rp::Block<Uart::Regs>::reset));
      },
      true);

    // 3. the DMA held in reset: channel, its count and INTE0 gone; the driver takes it out of reset and writes the
    //    interrupt enable again - the next frame's completion interrupt proves it
    loseCompletion("DMA block held in reset", 3, [] {
        apply(set(Kvasir::Rp::Block<Dma::Regs>::reset));
    });

    // 4. and 5. the UART left enabled with its transmit side switched off: the channel stalls; set up again at the
    //    give-up, or every later frame would time out too
    loseCompletion("UARTCR.TXE cleared", 4, [] { apply(clear(Uart::Regs::UARTCR::txe)); });
    loseCompletion("UARTDMACR.TXDMAE cleared", 5, [] {
        apply(clear(Uart::Regs::UARTDMACR::txdmae));
    });

    // a completion interrupt that is no completion
    forcedCompletion();

    // the receive side after a UART reset with nothing to send
    receiveSideReset();

    // 6. a UART reset receive() repairs while a frame is in flight: the frame counts on the transmit side
    resetRepairedByReceive(6);

    judge(Uart::txTimeouts() == 6 && Uart::operationState() == State::succeeded,
          "six transfers counted, the UART in use again");

    UC_LOG_I("UARTTO|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
