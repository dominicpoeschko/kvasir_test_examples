// 07_uart_echo: UART0 on the TX/RX header pins at 115200 8N1. Received bytes are collected
// into a line and sent back, prefixed; a banner goes out at boot.
//
// Connect a 3.3 V USB-serial adapter: its RX to the board's TX (GPIO0), its TX to RX (GPIO1),
// GND to GND. Type a line, press Enter, and it comes back as "echo: <line>".
//
// What it shows
//   - Kvasir::UART::UartBehavior<Config, Clock, Dma, channel, priority, RxBufferSize>: the baud
//     divisors are computed and checked at compile time, RX goes through the UART interrupt
//     into a lock-free queue, TX goes out by DMA
//   - the DMA controller as a Startup-list entry (Kvasir::DMA::DmaBase) that drivers borrow
//     channels from; a driver's channel is checked against its DmaBase at compile time
//   - sendNocopy(): the buffer must stay untouched until transferInProgress() is false,
//     so every send here sits behind that check - the one spelling of the act
//   - Uart::receive(optional<byte>&): one byte out of the queue; an RX overrun shows up as an
//     empty optional
//   - the transmit buffer is sized from the three pieces that go into it, not by hand
//   - a line longer than the buffer is echoed in pieces without losing a byte: the one
//     that did not fit is carried over and starts the next piece
#include "Board.hpp"

#include <algorithm>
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

namespace HW {
// UART0 on the board's TX/RX pins (their F2 function). The PL011 counts clk_peri, which the clock
// settings run at the system clock; a `clockSpeed` that is not that clock is a build error.
// Pins the instance cannot reach are rejected at compile time too.
struct UartConfig {
    static constexpr auto clockSpeed = clockSpeedValue;

    static constexpr auto instance      = Board::uartInstance;
    static constexpr auto txPinLocation = Pin::uart_tx{};
    static constexpr auto rxPinLocation = Pin::uart_rx{};   // Kvasir::Io::NotUsed<>{} for TX-only
    static constexpr auto baudRate      = 115'200;
    static constexpr auto dataBits      = Kvasir::Hal::Uart::DataBits::bits8;
    static constexpr auto parity        = Kvasir::Hal::Uart::Parity::none;
    static constexpr auto stopBits      = Kvasir::Hal::Uart::StopBits::stop1;
    static constexpr auto isrPriority   = 3;
};
}   // namespace HW

using Clock = HW::SystickClock;

// The DMA controller: one channel, and room for the completion callbacks the drivers install
// (a captureless lambda fits in 4 bytes). Channel 0 goes to the UART's transmitter. The
// interrupt priority is stated: the driver's default is 0, the highest.
struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

// 256 bytes of receive queue between the ISR and the loop.
using Uart = Kvasir::UART::
  UartBehavior<HW::UartConfig, Clock, Dma, Dma::Channel::ch0, Dma::Priority::low, 256>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Uart>;

namespace {
constexpr std::string_view banner = "\r\nKvasir 07_uart_echo: type a line and press Enter\r\n";
constexpr std::string_view prefix = "echo: ";
constexpr std::string_view eol    = "\r\n";

// The longest line that is echoed in one piece; the transmit buffer holds exactly one
// echo of it, prefix and line ending included, so the sizes cannot drift apart.
constexpr std::size_t lineCapacity = 128;
constexpr std::size_t txCapacity   = prefix.size() + lineCapacity + eol.size();

std::span<std::byte const> asBytes(std::string_view s) {
    return std::as_bytes(std::span{s.data(), s.size()});
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("07_uart_echo: UART{} TX GPIO{} / RX GPIO{}, {} baud",
             HW::UartConfig::instance,
             Kvasir::Io::pinNumber(HW::UartConfig::txPinLocation),
             Kvasir::Io::pinNumber(HW::UartConfig::rxPinLocation),
             HW::UartConfig::baudRate);

    // Nothing is on the wire at boot, so the banner cannot be refused; the check is the one
    // every sendNocopy() sits behind, and a warning rather than a spin says if it ever is.
    if(Uart::transferInProgress()) {
        UC_LOG_W("banner not sent: a transfer was already in progress at boot");
    } else {
        Uart::sendNocopy(asBytes(banner));
    }

    // Everything handed to sendNocopy() has to outlive the transfer. Locals of a main() that
    // never returns do: they live as long as the program, without being globals.
    std::array<std::byte, lineCapacity> line{};
    std::size_t                         lineLength = 0;
    std::array<std::byte, txCapacity>   txBuffer{};

    // The byte that arrived when the line was full: it belongs to the next piece, so it
    // starts the next line instead of being dropped.
    std::optional<std::byte> carry{};

    std::uint32_t overruns    = 0;
    std::uint32_t linesEchoed = 0;
    bool          pendingEcho = false;

    while(true) {
        // Drain what the ISR queued. std::nullopt marks an RX overrun (the FIFO filled before
        // the interrupt got to it); the bytes before it are intact.
        std::optional<std::byte> received{};
        while(Uart::receive(received)) {
            if(!received) {
                ++overruns;
                UC_LOG_W("rx overrun #{}", overruns);
                continue;
            }
            auto const c = static_cast<char>(*received);
            if(c == '\r' || c == '\n') {
                if(lineLength > 0) { pendingEcho = true; }
            } else if(lineLength < line.size()) {
                line[lineLength++] = *received;
            } else {
                carry       = *received;   // buffer full: echo what we have, keep this byte
                pendingEcho = true;
            }
            if(pendingEcho) { break; }
        }

        // Assemble "echo: <line>\r\n" in the TX buffer and start the DMA. The line
        // buffer is only reset once the echo is under way, so a busy transmitter simply
        // delays the echo rather than losing it.
        if(pendingEcho && !Uart::transferInProgress()) {
            auto out = txBuffer.begin();
            out      = std::ranges::copy(asBytes(prefix), out).out;
            out      = std::ranges::copy(std::span{line}.first(lineLength), out).out;
            out      = std::ranges::copy(asBytes(eol), out).out;

            Uart::sendNocopy(std::span<std::byte const>{txBuffer.begin(), out});

            ++linesEchoed;
            UC_LOG_I("echoed line #{} ({} bytes)", linesEchoed, lineLength);
            apply(toggle(HW::Pin::led{}));

            lineLength  = 0;
            pendingEcho = false;
            if(carry) {
                line[lineLength++] = *carry;
                carry.reset();
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
