// 117_uart_detach: a UART that lets go of its line for a peer that is not powered, and takes it back. UART0
// starts detached (`startDetached`), is looped back to itself (jumper TX to RX, as 33_uart_fifo), attached,
// detached in the middle of a transfer and attached again. Judges itself: one line per check, then
// DETACH|DONE|ok=..|fail=..
//
// What it shows
//   - `UartConfig::startDetached = true`: the port comes up with both pins as inputs without pulls (the
//     pad's function select is SIO, pull-up and pull-down off, output disabled) and its receive interrupts
//     masked - nothing driven into a module without supply, nothing read from a line it holds low
//   - `Uart::setAttached(true)`: the pins are the UART's again (function select UART), whatever the receive
//     FIFO collected meanwhile and the error flags it left are dropped, receiving starts clean
//   - `Uart::setAttached(false)` during a DMA transmit: the DMA stops, a block reset empties the TX FIFO (the
//     PL011 has no flush), the pins float, no receive interrupt runs any more; transferInProgress() is false
//     when setAttached() returns, not 33 frame times later
//   - `Uart::rxBreaks()`: a break on the line (the peer held it low: reset, lost its supply) is counted and pushed as
//     an empty optional, not logged as a character error - UARTLCR_H.BRK sends one over the loopback
//   - `Uart::attached()`; and that a transmit-only UART or a UartStream with startDetached does not compile
//     (neither has setAttached(): their pins would float for good; -DEXAMPLE117_TX_ONLY shows the first)
#include "AssertMessage.hpp"
#include "Board.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <array>
#include <atomic>
#include <chip/rp_common/UART.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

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

    // The peer is not powered at startup: the pins float until the application attaches the port.
    static constexpr bool startDetached = true;
};
}   // namespace HW

using Clock = HW::SystickClock;

struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma  = Kvasir::DMA::DmaBase<DmaConfig>;
using Uart = Kvasir::UART::
  UartBehavior<HW::UartConfig, Clock, Dma, Dma::Channel::ch0, Dma::Priority::low, 512>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Uart>;

#ifdef EXAMPLE117_TX_ONLY
// A transmit-only UART that starts detached could never take its pin back:
//   error: static assertion failed: startDetached needs a receiving UART (rxPinLocation): only it has
//   setAttached()
struct TxOnlyConfig : HW::UartConfig {
    static constexpr auto rxPinLocation = Kvasir::Io::NotUsed<>{};
};

using TxOnly
  = Kvasir::UART::UartBehavior<TxOnlyConfig, Clock, Dma, Dma::Channel::ch0, Dma::Priority::low, 0>;
static_assert(TxOnly::startDetached);
#endif

namespace {
constexpr std::size_t burstSize = 64;
constexpr std::size_t longSize  = 256;
constexpr auto        burstTime = HW::uartWireTime(burstSize, HW::UartConfig::baudRate);
constexpr auto        longTime  = HW::uartWireTime(longSize, HW::UartConfig::baudRate);
// what the TX FIFO would still send after the DMA stops without the block reset: 32 entries and the
// shift register
constexpr auto fifoTime = HW::uartWireTime(33, HW::UartConfig::baudRate);
// the detach resets the block instead: the transmitter is idle within a few microseconds
constexpr auto flushBound = std::chrono::microseconds{100};
// the receive-timeout interrupt comes 32 bit periods after the last byte
constexpr auto settle = 2ms;
// where the long transfer is cut: well inside it
constexpr auto cutAfter = longTime / 4;
static_assert(cutAfter + settle < longTime,
              HW::msg("the long transfer takes ",
                      longTime.count(),
                      " us: cut it before its end"));

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool good) { (good ? ok : fail) += 1; }

std::string_view verdict(bool good) {
    return good ? std::string_view{"ok"} : std::string_view{"MISMATCH"};
}

// What a pin is right now: its function select and its pad.
template<typename Pin>
struct PinState {
    unsigned funcsel;
    bool     pullUp;
    bool     pullDown;
    bool     inputEnabled;
    bool     outputDisabled;
};

template<typename Pin>
PinState<Pin> pinState() {
    constexpr int n = Kvasir::Io::pinNumber(Pin{});
    using Ctrl      = Kvasir::Peripheral::IO_BANK0::Registers<>::GPIO<n>::CTRL;
    using Pad       = Kvasir::Peripheral::PADS_BANK0::Registers<>::GPIO<n>::PAD;
    auto const pad
      = apply(read(Pad::pue), read(Pad::pde), read(Pad::ie), read(Pad::od));   // one load
    return {static_cast<unsigned>(get<0>(apply(read(Ctrl::funcsel)))),
            get<0>(pad) != 0,
            get<1>(pad) != 0,
            get<2>(pad) != 0,
            get<3>(pad) != 0};
}

template<typename Pin>
using FuncselOf =
  typename Kvasir::Peripheral::IO_BANK0::Registers<>::GPIO<Kvasir::Io::pinNumber(Pin{})>::CTRL;

template<typename Pin>
constexpr unsigned sioFunction = static_cast<unsigned>(FuncselOf<Pin>::FUNCSELVal::sio);
template<typename Pin>
constexpr unsigned uartFunction = static_cast<unsigned>(FuncselOf<Pin>::FUNCSELVal::uart);

// Detached: SIO, input, no pulls, output disabled.
template<typename Pin>
bool floating(PinState<Pin> const& s) {
    return s.funcsel == sioFunction<Pin> && !s.pullUp && !s.pullDown && s.inputEnabled
        && s.outputDisabled;
}

template<typename Pin>
void logPin(std::string_view     when,
            std::string_view     name,
            PinState<Pin> const& s,
            bool                 good) {
    UC_LOG_I("DETACH|PIN|{}|{}|funcsel={}|pue={}|pde={}|ie={}|od={}|{}",
             when,
             name,
             s.funcsel,
             s.pullUp,
             s.pullDown,
             s.inputEnabled,
             s.outputDisabled,
             verdict(good));
}

void checkFloating(std::string_view when) {
    auto const tx     = pinState<HW::Pin::uart_tx>();
    auto const rx     = pinState<HW::Pin::uart_rx>();
    bool const txGood = floating(tx);
    bool const rxGood = floating(rx);
    judge(txGood);
    judge(rxGood);
    logPin(when, "tx", tx, txGood);
    logPin(when, "rx", rx, rxGood);
}

void checkUart(std::string_view when) {
    auto const tx     = pinState<HW::Pin::uart_tx>();
    auto const rx     = pinState<HW::Pin::uart_rx>();
    bool const txGood = tx.funcsel == uartFunction<HW::Pin::uart_tx> && !tx.outputDisabled;
    bool const rxGood = rx.funcsel == uartFunction<HW::Pin::uart_rx> && rx.inputEnabled;
    judge(txGood);
    judge(rxGood);
    logPin(when, "tx", tx, txGood);
    logPin(when, "rx", rx, rxGood);
}

struct Received {
    std::size_t bytes;
    std::size_t errors;
};

Received drain() {
    Received                 r{};
    std::optional<std::byte> b{};
    while(Uart::receive(b)) { (b ? r.bytes : r.errors) += 1; }
    return r;
}

std::array<std::byte, longSize> tx{};

// A burst out and back: every byte, in order, no receive error.
void echo(std::string_view when) {
    auto const stale = drain();
    for(std::size_t i = 0; i < burstSize; ++i) { tx[i] = static_cast<std::byte>(0xA5U ^ i); }
    Uart::sendNocopy(std::span{tx}.first(burstSize));
    std::array<std::byte, burstSize> rx{};
    std::size_t                      got    = 0;
    std::size_t                      errors = 0;
    auto const                       until  = Clock::now() + burstTime * 2 + settle;
    std::optional<std::byte>         b{};
    while(got < burstSize && Clock::now() < until) {
        while(got < burstSize && Uart::receive(b)) {
            if(b) {
                rx[got++] = *b;
            } else {
                ++errors;
            }
        }
    }
    bool const good = stale.bytes == 0 && stale.errors == 0 && got == burstSize && errors == 0
                   && std::ranges::equal(rx, std::span{tx}.first(burstSize));
    judge(good);
    if(got == 0) { UC_LOG_W("DETACH|ECHO|{}|nothing came back - is TX jumpered to RX?", when); }
    UC_LOG_I("DETACH|ECHO|{}|stale before:{}+{} errors|{} of {} back|{} errors|{}",
             when,
             stale.bytes,
             stale.errors,
             got,
             burstSize,
             errors,
             verdict(good));
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("117_uart_detach: UART{} at {} baud, starts detached, TX -> RX looped back",
             HW::UartConfig::instance,
             HW::UartConfig::baudRate);

    // 1. As it came up: let go of.
    judge(!Uart::attached());
    UC_LOG_I("DETACH|BOOT|attached={}|{}", Uart::attached(), verdict(!Uart::attached()));
    checkFloating("boot");

    // 2. A transmit while detached reaches no pin, and no receive interrupt runs.
    static_cast<void>(Uart::rxInterrupts.exchange(0, std::memory_order_relaxed));
    Uart::sendNocopy(std::span{tx}.first(burstSize));
    Clock::delay(burstTime + settle);
    auto const quiet     = drain();
    auto const quietIsrs = Uart::rxInterrupts.exchange(0, std::memory_order_relaxed);
    bool const quietGood = quiet.bytes == 0 && quiet.errors == 0 && quietIsrs == 0;
    judge(quietGood);
    UC_LOG_I("DETACH|QUIET|sent {} B detached|received {}+{} errors|rx interrupts {}|{}",
             burstSize,
             quiet.bytes,
             quiet.errors,
             quietIsrs,
             verdict(quietGood));

    // 3. Attached: the UART's pins, a clean start, an echo.
    Uart::setAttached(true);
    judge(Uart::attached());
    checkUart("attached");
    echo("attached");

    // 4. Detached in the middle of a long transmit.
    drain();
    for(std::size_t i = 0; i < longSize; ++i) { tx[i] = static_cast<std::byte>(i); }
    Uart::sendNocopy(std::span{tx});
    Clock::delay(cutAfter);
    Uart::setAttached(false);
    // the DMA stops and the block reset empties the TX FIFO: nothing is left to shift out
    auto const cutAt = Clock::now();
    while(Uart::transferInProgress() && Clock::now() - cutAt < fifoTime + settle) {}
    auto const drained
      = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - cutAt);
    bool const abandoned = !Uart::transferInProgress() && drained < flushBound;
    Clock::delay(settle);
    auto const beforeCut = drain();
    static_cast<void>(Uart::rxInterrupts.exchange(0, std::memory_order_relaxed));
    Clock::delay(longTime);
    auto const afterCut  = drain();
    auto const afterIsrs = Uart::rxInterrupts.exchange(0, std::memory_order_relaxed);
    bool const cutGood   = abandoned && !Uart::attached() && beforeCut.bytes > 0
                        && beforeCut.bytes < longSize && afterCut.bytes == 0 && afterCut.errors == 0
                        && afterIsrs == 0;
    judge(cutGood);
    UC_LOG_I(
      "DETACH|CUT|{} B sent, detached after {}|idle {} later (unflushed FIFO: {})|{} B back "
      "before|{}+{} errors, {} "
      "rx interrupts after|{}",
      longSize,
      cutAfter,
      drained,
      fifoTime,
      beforeCut.bytes,
      afterCut.bytes,
      afterCut.errors,
      afterIsrs,
      verdict(cutGood));
    checkFloating("cut");

    // 5. Attached again: nothing stale, the echo as before.
    Uart::setAttached(true);
    checkUart("again");
    echo("again");

    // 6. A break on the looped-back line (UARTLCR_H.BRK held for four frames, RP2350 datasheet 12.1.8: "at least two
    //    complete frames"): the receiver takes it as a break (UARTDR.BE), rxBreaks() counts it and receive() hands
    //    out an empty optional for it - a state of the line, not logged as a character error.
    drain();
    auto const breaksBefore = Uart::rxBreaks();
    using LcrH = Kvasir::Peripheral::UART::Registers<HW::UartConfig::instance>::UARTLCR_H;
    apply(set(LcrH::brk));
    Clock::delay(HW::uartWireTime(4, HW::UartConfig::baudRate));
    apply(clear(LcrH::brk));
    Clock::delay(settle);
    auto const afterBreak = drain();
    auto const breaks     = Uart::rxBreaks() - breaksBefore;
    bool const breakGood  = breaks >= 1 && afterBreak.errors == breaks && afterBreak.bytes == 0;
    judge(breakGood);
    UC_LOG_I("DETACH|BREAK|rxBreaks +{}|received {}+{} empty|{}",
             breaks,
             afterBreak.bytes,
             afterBreak.errors,
             verdict(breakGood));
    echo("after the break");

    UC_LOG_I("DETACH|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
