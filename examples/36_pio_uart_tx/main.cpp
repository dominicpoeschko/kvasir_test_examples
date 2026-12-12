// 36_pio_uart_tx: a UART transmitter made of a PIO state machine. It sends a line once a
// second on the uart_tx pin; with that pin jumpered to uart_rx, the hardware UART receives
// it and the loop logs what came back. pico-examples' pio/uart_tx.
//
// What it shows
//   - a program with `.side_set 1 opt` (TxProgram, `a.sideSet(1, true)`): the side-set and `out pins` share the
//     TX pin, so the config lists it as both outPins and sidesetPins (the driver configures
//     it once) with sidesetOptional = true
//   - pinsInitialHigh: the line idles high before the machine starts, so the first byte has
//     a clean start bit
//   - the divider from a baud rate: the program exports its CyclesPerBit (`.define public`,
//     eight), so clockDiv = clk_sys / (CyclesPerBit * baud), and the baud rate the 16.8
//     divider really produces - the driver's own getDiv() rounding, not a restatement of
//     it - is checked against the request at compile time
//   - joinTx: an eight-deep TX FIFO, since the machine only transmits; a push into it waits
//     at most a few byte times (HW::uartWireTime) and says so if the machine has stalled
//   - the hardware UART as a receiver only (txPinLocation = NotUsed), read through
//     Uart::receive()
//   - a driver over a state machine: PioUartTx derives from Kvasir::Pio::StartupOf<TxSm>, which
//     gives Startup the machine's eight entry members (Provides, Claims, the init steps, the
//     runtime inits), and exposes only its own tryPush(); the machine's debug reads
//     (StateMachine::pc(), pinCtrl(), enabledMask()) are logged once at the start
#include "AssertMessage.hpp"
#include "Board.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <array>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/UART.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

namespace HW {
constexpr std::uint32_t baud = 115'200;

// pico-examples' uart_tx, built by the compiler (chip_rp_common pio/Asm.hpp): an 8N1 transmitter,
// one bit per CyclesPerBit state-machine cycles. The side-set and the `out` share the TX pin:
// side-set for the start and stop bits, `out` for the data. The stop bit is also the idle state,
// so a stall in `pull` holds the line high. The divider below is derived from CyclesPerBit, which
// the program's delays are written in.
struct TxProgram : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    constexpr unsigned cyclesPerBitHere = 8;
    a.sideSet(1, true);                             // .side_set 1 opt
    a.pull().side(1).delay(cyclesPerBitHere - 1);   // stop bit, or stall with the line idle (high)
    a.set(Set::x, 7).side(0).delay(cyclesPerBitHere
                                   - 1);   // bit counter; start bit for eight cycles
    a.label("bitloop");
    a.out(Out::pins, 1);                                        // one data bit from the OSR
    a.jmp(Cond::xDec, "bitloop").delay(cyclesPerBitHere - 2);   // cyclesPerBitHere cycles per bit
})> {
    static constexpr int cyclesPerBit = 8;
};

struct TxSmConfig {
    static constexpr auto   clockSpeed      = HW::clockSpeedValue;
    static constexpr auto   pioInstance     = 0;
    static constexpr auto   smInstance      = 0;
    static constexpr auto   outPins         = brigand::list<Pin::uart_tx>{};
    static constexpr auto   sidesetPins     = brigand::list<Pin::uart_tx>{};
    static constexpr bool   sidesetOptional = true;
    static constexpr auto   pinsInitialHigh = brigand::list<Pin::uart_tx>{};
    static constexpr double clockDiv
      = static_cast<double>(HW::clockSpeedValue) / (TxProgram::cyclesPerBit * baud);
    static constexpr bool joinTx        = true;
    static constexpr bool outShiftRight = true;   // LSB first, as a UART wants
};

// The divider as the hardware will hold it: Kvasir::Pio::getDiv() is the driver's own 16.8
// split (integer part, fraction in 1/256, truncated), so this is the rate the machine runs
// at, not a second opinion on the rounding. The baud rate that comes out has to be within
// what an 8N1 receiver tolerates.
constexpr auto   txDiv        = Kvasir::Pio::getDiv(TxSmConfig::clockDiv);
constexpr double txDivFixed   = txDiv.first + txDiv.second / 256.0;
constexpr double txActualBaud = HW::clockSpeedValue / (TxProgram::cyclesPerBit * txDivFixed);
static_assert(txActualBaud > 0.99 * baud && txActualBaud < 1.01 * baud,
              HW::msg("the PIO divider ",
                      txDiv.first,
                      "+",
                      txDiv.second,
                      "/256 cannot reach the baud rate within 1 %"));

// The hardware UART listens on uart_rx; its TX pin is the PIO's.
struct UartConfig {
    static constexpr auto clockSpeed    = clockSpeedValue;
    static constexpr auto instance      = Board::uartInstance;
    static constexpr auto txPinLocation = Kvasir::Io::NotUsed<>{};
    static constexpr auto rxPinLocation = Pin::uart_rx{};
    static constexpr auto baudRate      = baud;
    static constexpr auto dataBits      = Kvasir::Hal::Uart::DataBits::bits8;
    static constexpr auto parity        = Kvasir::Hal::Uart::Parity::none;
    static constexpr auto stopBits      = Kvasir::Hal::Uart::StopBits::stop1;
    static constexpr auto isrPriority   = 3;
};
}   // namespace HW

using Clock = HW::SystickClock;
using TxSm  = Kvasir::Pio::StateMachine<HW::TxProgram, HW::TxSmConfig>;

// The transmitter as a driver: Startup sees the state machine's entry through the base, the
// application sees tryPush() and nothing else of the machine.
struct PioUartTx : Kvasir::Pio::StartupOf<TxSm> {
    [[nodiscard]] static bool tryPush(std::uint32_t word) { return TxSm::tryPush(word); }
};

struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma  = Kvasir::DMA::DmaBase<DmaConfig>;
using Uart = Kvasir::UART::
  UartBehavior<HW::UartConfig, Clock, Dma, Dma::Channel::ch0, Dma::Priority::low, 256>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         PioUartTx,
                                         Dma,
                                         Uart>;

namespace {
constexpr std::string_view lineEnd = "\r\n";
constexpr std::string_view text    = "Hello, world! (from PIO)\r\n";
static_assert(text.ends_with(lineEnd),
              "the log strips LineEnd off what came back");

constexpr auto period = 1s;

// The whole line on the wire (8N1, ten bit times a byte) has to fit the receive window
// with room to spare, or the "nothing received" branch would fire on a working jumper.
constexpr auto wireTime       = HW::uartWireTime(text.size(), HW::baud);
constexpr auto receiveTimeout = 20ms;
static_assert(wireTime * 2 < receiveTimeout,
              HW::msg("Text takes ",
                      wireTime.count(),
                      " us on the wire; the receive window must be over twice that"));

// One byte into the state machine's TX FIFO. The FIFO is eight deep and drains one byte
// per byte time, so a push never waits longer than that unless the machine has stopped;
// PushMargin byte times is the deadline, and running into it is reported, not spun on.
constexpr auto byteTime   = HW::uartWireTime(1, HW::baud);
constexpr auto pushMargin = 4;
constexpr auto pushWait   = byteTime * pushMargin;

[[nodiscard]] bool putc(char c) {
    auto const word     = static_cast<std::uint32_t>(static_cast<unsigned char>(c));
    auto const deadline = Clock::now() + pushWait;
    while(!PioUartTx::tryPush(word)) {
        if(Clock::now() >= deadline) {
            UC_LOG_W("TX FIFO still full after {}: is the state machine running?", pushWait);
            return false;
        }
    }
    return true;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "36_pio_uart_tx: PIO0 SM0 transmits at {} baud ({} cycles per bit, divider {}) on the TX "
      "pin; UART{} listens on RX; a line every {}",
      HW::baud,
      HW::TxProgram::cyclesPerBit,
      HW::TxSmConfig::clockDiv,
      HW::UartConfig::instance,
      period);
    // The machine's state as the hardware has it: stalled in `pull` (the first instruction,
    // program offset 0) with an empty FIFO, the TX pin as OUT base and side-set base.
    UC_LOG_I("TX machine: pc {} (offset {}), PINCTRL {:#010x}, enabled machines {:#x}",
             TxSm::pc(),
             TxSm::offset,
             TxSm::pinCtrl(),
             TxSm::enabledMask());

    // Sized by what is sent: a longer Text grows the buffer, not an overrun.
    std::array<char, text.size()> received{};

    HW::Every<Clock> tick{period};
    std::uint32_t    round = 0;

    while(true) {
        if(tick.due()) {
            ++round;
            apply(set(HW::Pin::led{}));

            std::optional<std::byte> stale{};
            while(Uart::receive(stale)) {}
            std::size_t sent = 0;
            for(auto const c : text) {
                if(!putc(c)) { break; }
                ++sent;
            }

            std::size_t              got      = 0;
            auto const               deadline = Clock::now() + receiveTimeout;
            std::optional<std::byte> b{};
            while(got < received.size() && Clock::now() < deadline) {
                while(got < received.size() && Uart::receive(b)) {
                    if(b) { received[got++] = static_cast<char>(*b); }
                }
            }
            apply(clear(HW::Pin::led{}));

            if(got == 0) {
                UC_LOG_I("round {}: sent {} bytes; nothing received - jumper TX to RX to see them",
                         round,
                         sent);
            } else {
                std::string_view line{received.data(), got};
                if(line.ends_with(lineEnd)) { line.remove_suffix(lineEnd.size()); }
                UC_LOG_I("round {}: sent {} bytes, UART received {}: {}", round, sent, got, line);
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
