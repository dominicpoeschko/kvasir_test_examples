// 33_uart_fifo: UART0 with its 32-byte FIFOs on, looped back to itself (jumper TX to RX).
// Bursts of 64 bytes go out by DMA; the loop counts how many receive interrupts each burst
// cost and checks every byte came back. pico-examples' uart_advanced, whose point is the
// FIFO switch and the interrupt-driven receive.
//
// What it shows
//   - `fifo = true` in the UART config (chip/rp_common/UART.hpp; the default, spelled out
//     here with its levels): UARTLCR_H.FEN, the
//     trigger levels (rxFifoLevel / txFifoLevel, FifoLevel::ratio1to2 = 16 of 32 entries), and
//     the receive-timeout interrupt that delivers a burst's tail below the level
//   - what a FIFO buys: a 64-byte burst is 64 receive interrupts without it and about
//     five with it (four at half full, one timeout); the driver counts them (rxInterrupts,
//     read and reset in one exchange, so no increment from the ISR is lost between the two)
//   - the driver's ISR drains the FIFO until UARTFR.RXFE, so the queue between the ISR and
//     the loop (256 bytes here) is what sizes a burst, not the FIFO
//   - the same sendNocopy() / receive() interface as 07_uart_echo; sendNocopy() reads
//     the buffer in place, so transferInProgress() is checked before it is rewritten
//   - a receive error in the stream: once a round TX sends a break (UARTLCR_H.BRK held for
//     three frames; the datasheet asks for at least two), the receiver loads one 0 character
//     with BE set, and receive() hands it out as an empty optional, not as a 0 byte
//   - the burst's time on the wire computed from the config (HW::uartWireTime) and checked
//     against the receive window by static_assert, instead of "5.6 ms" in a comment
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

    // The FIFOs. The receive interrupt fires at 16 of 32 bytes; a tail below that arrives
    // with the receive-timeout interrupt, 32 bit periods (280 us at this baud) after the
    // last byte.
    static constexpr bool fifo        = true;
    static constexpr auto rxFifoLevel = Kvasir::UART::FifoLevel::ratio1to2;
    static constexpr auto txFifoLevel = Kvasir::UART::FifoLevel::ratio1to2;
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
constexpr std::size_t burstSize = 64;
constexpr auto        period    = 1s;

// What the burst takes on the wire at the config's baud rate (8N1, ten bits a byte). The
// window the loop waits for the echo has to cover it; the assert says so where the numbers
// are, not in a comment that a baud change misses.
constexpr auto wireTime    = HW::uartWireTime(burstSize, HW::UartConfig::baudRate);
constexpr auto burstWindow = 100ms;
static_assert(wireTime < burstWindow,
              HW::msg("the burst takes ",
                      wireTime.count(),
                      " us on the wire; the receive window must outlast it"));

// The break: three frames low, then time for the receive-timeout interrupt (32 bit periods)
// to deliver the break character.
constexpr auto breakTime   = HW::uartWireTime(3, HW::UartConfig::baudRate);
constexpr auto breakSettle = 1ms;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "33_uart_fifo: UART{} at {} baud, FIFOs on (rx level 1/2), {}-byte bursts ({} on the "
      "wire) TX -> RX every {}",
      HW::UartConfig::instance,
      HW::UartConfig::baudRate,
      burstSize,
      wireTime,
      period);

    // The DMA reads txBurst in place: it is only rewritten once the transfer is over.
    std::array<std::byte, burstSize> txBurst{};
    std::array<std::byte, burstSize> rxBurst{};

    HW::Every<Clock> tick{period};
    std::uint32_t    round = 0;

    while(true) {
        if(tick.due()) {
            ++round;

            // A burst takes WireTime and the last one went out a Period ago, so this never
            // waits; but the buffer is the DMA's until it has, so it is checked, not assumed.
            if(Uart::transferInProgress()) {
                UC_LOG_W("round {}: the previous burst is still going out, waiting {}",
                         round,
                         wireTime);
                Clock::delay(wireTime);
            }
            for(std::size_t i = 0; i < burstSize; ++i) {
                txBurst[i] = static_cast<std::byte>((round * 31U + i) & 0xFFU);
            }
            std::optional<std::byte> stale{};
            while(Uart::receive(stale)) {}   // anything left from a previous round

            apply(set(HW::Pin::led{}));
            Uart::sendNocopy(std::span<std::byte const>{txBurst});

            // Collect the echo: BurstSize bytes, or whatever arrived within the window.
            std::size_t              got      = 0;
            std::uint32_t            overruns = 0;
            auto const               deadline = Clock::now() + burstWindow;
            std::optional<std::byte> b{};
            while(got < burstSize && Clock::now() < deadline) {
                while(got < burstSize && Uart::receive(b)) {
                    if(!b) {
                        ++overruns;
                    } else {
                        rxBurst[got++] = *b;
                    }
                }
            }
            apply(clear(HW::Pin::led{}));

            bool const intact = got == burstSize && rxBurst == txBurst;
            // Read and reset in one step: the ISR's fetch_add cannot slip between a load
            // and a store(0). Whatever the next round's interrupts are, they start from 0.
            auto const isrs = Uart::rxInterrupts.exchange(0, std::memory_order_relaxed);
            if(got == 0) {
                UC_LOG_W("round {}: nothing received - is TX jumpered to RX?", round);
            } else {
                UC_LOG_I("round {}: {} of {} bytes back in {} receive interrupts, {} overruns, {}",
                         round,
                         got,
                         burstSize,
                         isrs,
                         overruns,
                         intact ? "verified" : "MISMATCH");
            }

            // A break, and what the receiver makes of it: one error marker, no byte.
            while(Uart::receive(b)) {}
            apply(set(Uart::Regs::UARTLCR_H::brk));
            Clock::delay(breakTime);
            apply(clear(Uart::Regs::UARTLCR_H::brk));
            Clock::delay(breakSettle);
            std::uint32_t errorMarkers = 0;
            std::uint32_t breakBytes   = 0;
            while(Uart::receive(b)) {
                if(!b) {
                    ++errorMarkers;
                } else {
                    ++breakBytes;
                }
            }
            if(got != 0) {
                UC_LOG_I("round {}: break sent, {} error marker(s) and {} byte(s) received, {}",
                         round,
                         errorMarkers,
                         breakBytes,
                         errorMarkers == 1 && breakBytes == 0 ? std::string_view{"as expected"}
                                                              : std::string_view{"UNEXPECTED"});
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
