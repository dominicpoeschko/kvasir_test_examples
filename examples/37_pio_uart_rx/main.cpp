// 37_pio_uart_rx: a UART receiver made of a PIO state machine, interrupt driven. The
// hardware UART sends a line once a second on uart_tx; jumpered to uart_rx, the state
// machine receives it, a PIO interrupt moves each byte into a queue, and the loop logs the
// line. A framing error (a break on the line) is a PIO IRQ flag the program raises, routed
// to the same interrupt on the RP2350; the RP2040 routes flags 0..3 only, so there the
// sticky flag is polled from the loop. pico-examples' pio/uart_rx (uart_rx_intr).
//
// What it shows
//   - Kvasir::Pio::RxNotEmptyIrq / FlagIrq (chip/rp_common/PioIrq.hpp): one Startup entry
//     per source on one of the instance's two NVIC lines - this machine's RX FIFO, and the
//     IRQ flag the program's `irq 4 rel` sets; Startup generates the line's ISR
//   - jmpPin: the program's `jmp pin` tests the RX line where the stop bit should be
//   - inPullUp: the RX line idles high, so the pad's pull-up keeps it there when nothing
//     drives it (no jumper = no start bits, instead of noise)
//   - the received byte sits in the top eight bits of the FIFO word (shift right, 32-bit
//     threshold, a manual push): word >> 24
//   - ISR to loop through Kvasir::Atomic::Queue, as 07 does with the hardware UART; a byte
//     the queue has no room for is counted (dropped), not lost in silence
//   - the program's CyclesPerBit (RxProgram, the delays of the program are written in it) is what the clock
//     divider is computed from, so the two cannot drift apart; the receive window is
//     checked against the line's time on the wire (HW::uartWireTime) by static_assert
#include "AssertMessage.hpp"
#include "Board.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <array>
#include <atomic>
#include <chip/rp_common/PioIrq.hpp>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/UART.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Atomic/Queue.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>

// pico-examples' uart_rx, built by the compiler (chip_rp_common pio/Asm.hpp): an 8N1 receiver with
// a framing check. `jmp pin` tests the RX line where the stop bit should be; a bad stop bit (a
// framing error or a break) raises IRQ flag 4 (+ the machine's number) instead of pushing the
// byte, and waits for the line to idle. One bit is CyclesPerBit state-machine cycles: `in` plus
// the `jmp` with its delay; the clock divider is derived from it.
struct RxProgram : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    constexpr unsigned cyclesPerBitHere = 8;
    a.label("start");
    a.wait(0, Wait::pin, 0);      // the start bit
    a.set(Set::x, 7).delay(10);   // bit counter; then to the middle of the first data bit
    a.label("bitloop");
    a.in(In::pins, 1);                                          // sample
    a.jmp(Cond::xDec, "bitloop").delay(cyclesPerBitHere - 2);   // cyclesPerBitHere cycles per bit
    a.jmp(Cond::pin, "good_stop");                              // the stop bit is high?
    a.irq(4, IrqMode::rel);    // no: a framing error or a break; flag it,
    a.wait(1, Wait::pin, 0);   // and wait for the line to idle
    a.jmp("start");
    a.label("good_stop");
    a.push();   // the byte, in the top eight bits of the word
})> {
    static constexpr int cyclesPerBit = 8;
};

using namespace std::chrono_literals;

namespace HW {
constexpr std::uint32_t baud = 115'200;

// The state machine runs at CyclesPerBit times the baud rate; the program says how many
// cycles it spends on a bit, the divider follows.
struct RxSmConfig {
    static constexpr auto   clockSpeed   = HW::clockSpeedValue;
    static constexpr auto   pioInstance  = 0;
    static constexpr auto   smInstance   = 0;
    static constexpr auto   inPins       = brigand::list<Pin::uart_rx>{};
    static constexpr auto   jmpPin       = brigand::list<Pin::uart_rx>{};
    static constexpr bool   inPullUp     = true;
    static constexpr double clockDiv     = static_cast<double>(HW::clockSpeedValue)
                                         / (static_cast<double>(RxProgram::cyclesPerBit) * baud);
    static constexpr bool   joinRx       = true;
    static constexpr bool   inShiftRight = true;    // LSB first
    static constexpr bool   autopush     = false;   // the program pushes after the stop bit check
};

// The hardware UART transmits on uart_tx; its RX pin is the PIO's.
struct UartConfig {
    static constexpr auto clockSpeed    = clockSpeedValue;
    static constexpr auto instance      = Board::uartInstance;
    static constexpr auto txPinLocation = Pin::uart_tx{};
    static constexpr auto rxPinLocation = Kvasir::Io::NotUsed<>{};
    static constexpr auto baudRate      = baud;
    static constexpr auto dataBits      = Kvasir::Hal::Uart::DataBits::bits8;
    static constexpr auto parity        = Kvasir::Hal::Uart::Parity::none;
    static constexpr auto stopBits      = Kvasir::Hal::Uart::StopBits::stop1;
    static constexpr auto isrPriority   = 3;
};
}   // namespace HW

using Clock = HW::SystickClock;
using RxSm  = Kvasir::Pio::StateMachine<RxProgram, HW::RxSmConfig>;

// The program's `irq 4 rel` on state machine 0 is flag 4, which reaches the NVIC on the
// RP2350 only. FramingMask is that flag's bit in the PIO's IRQ register: what the RP2040
// branch polls and clears.
constexpr unsigned      framingFlag    = RxSm::relativeFlag(4);
constexpr std::uint32_t framingMask    = Kvasir::Pio::flagMask<framingFlag>;
constexpr bool          flagInterrupts = !Kvasir::PinConfig::isRp2040(Kvasir::Chip::part);

void onRx();
void onFraming();

// Both on PIO0_IRQ_0, priority 2. On the RP2040 the framing entry declares nothing (nullptr).
using RxIrq      = Kvasir::Pio::RxNotEmptyIrq<RxSm::instance, 0, RxSm::sm, &onRx, 2>;
using FramingIrq = Kvasir::Pio::
  FlagIrq<RxSm::instance, 0, framingFlag, (flagInterrupts ? &onFraming : nullptr), 2>;

struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma  = Kvasir::DMA::DmaBase<DmaConfig>;
using Uart = Kvasir::UART::
  UartBehavior<HW::UartConfig, Clock, Dma, Dma::Channel::ch0, Dma::Priority::low, 0>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         RxSm,
                                         RxIrq,
                                         FramingIrq,
                                         Dma,
                                         Uart>;

namespace {
// OverflowPolicyIgnore: a push into a full queue does nothing, so the ISR checks for room
// first and counts what it had to drop (max_size() is what the queue holds).
Kvasir::Atomic::Queue<char, 256, Kvasir::Atomic::OverflowPolicyIgnore> received{};
std::atomic<std::uint32_t>                                             framingErrors{0};
std::atomic<std::uint32_t>                                             dropped{0};
std::atomic<std::uint32_t>                                             pioInterrupts{0};

constexpr std::string_view text    = "Hello, world from PIO with interrupts!\r\n";
constexpr std::string_view lineEnd = "\r\n";
static_assert(text.ends_with(lineEnd));

constexpr auto period        = 1s;
constexpr auto receiveWindow = 20ms;
static_assert(HW::uartWireTime(text.size(),
                               HW::baud)
                < receiveWindow,
              HW::msg("Text takes ",
                      HW::uartWireTime(text.size(),
                                       HW::baud)
                        .count(),
                      " us on the wire; the receive window must outlast it"));
static_assert(text.size() <= received.max_size(),
              "the queue holds a whole line");
}   // namespace

// Run from PIO0_IRQ_0, each when its source is pending. Drain the FIFO (the source clears with
// it); the framing flag is cleared after onFraming returns.
void onRx() {
    pioInterrupts.fetch_add(1, std::memory_order_relaxed);
    while(auto const word = RxSm::tryPop()) {
        if(received.size() < received.max_size()) {
            received.push(static_cast<char>(*word >> 24));
        } else {
            dropped.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

void onFraming() {
    pioInterrupts.fetch_add(1, std::memory_order_relaxed);
    framingErrors.fetch_add(1, std::memory_order_relaxed);
}

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "37_pio_uart_rx: PIO0 SM0 receives at {} baud on GPIO{} ({} cycles a bit, PIO0_IRQ_0: FIFO + "
      "flag {}); UART{} sends on TX every {}",
      HW::baud,
      Kvasir::Io::pinNumber(HW::Pin::uart_rx{}),
      RxProgram::cyclesPerBit,
      framingFlag,
      HW::UartConfig::instance,
      period);

    // Only the loop assembles the line; the ISR fills `received` above. Sized by the text
    // it collects, so it cannot overrun.
    std::array<char, text.size()> lineBuffer{};

    HW::Every<Clock> tick{period};
    std::uint32_t    round = 0;

    while(true) {
        if constexpr(!flagInterrupts) {
            if(RxSm::irqFlags() & framingMask) {
                RxSm::clearIrqFlags(framingMask);
                framingErrors.fetch_add(1, std::memory_order_relaxed);
            }
        }
        if(tick.due()) {
            ++round;
            apply(set(HW::Pin::led{}));
            Uart::sendNocopy(std::as_bytes(std::span{text}));

            std::size_t got      = 0;
            auto const  deadline = Clock::now() + receiveWindow;
            char        ch{};
            while(got < lineBuffer.size() && Clock::now() < deadline) {
                while(got < lineBuffer.size() && received.popInto(ch)) { lineBuffer[got++] = ch; }
            }
            apply(clear(HW::Pin::led{}));

            // Read and reset in one step, so an interrupt between the two is not lost;
            // the count is this round's, the next starts from zero.
            auto const interrupts = pioInterrupts.exchange(0, std::memory_order_relaxed);
            if(got == 0) {
                UC_LOG_I("round {}: nothing received - jumper TX to RX", round);
            } else {
                std::string_view line{lineBuffer.data(), got};
                if(line.ends_with(lineEnd)) { line.remove_suffix(lineEnd.size()); }
                UC_LOG_I(
                  "round {}: {} bytes in {} PIO interrupts, {} framing errors, {} dropped "
                  "so far: {}",
                  round,
                  got,
                  interrupts,
                  framingErrors.load(std::memory_order_relaxed),
                  dropped.load(std::memory_order_relaxed),
                  line);
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
