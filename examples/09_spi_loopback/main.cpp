// 09_spi_loopback: SPI0 on the SCK/MO/MI header pins, 1 MHz mode 0. Once a second a 16-byte
// pattern goes out on MOSI while MISO is captured; with a jumper from MO (GPIO23) to MI
// (GPIO20) the two match.
//
// What it shows
//   - HW::SpiStack<BaudRate, Mode> (common/Buses.hpp): the DMA controller with two channels
//     and the queued SPI master Kvasir::SPI::SPIQueued on them (Bus::Queued) - transmit and
//     receive both by DMA, the clock divider computed at compile time
//   - a raw full-duplex request: Request{.setup, .tx, .rx, .callback} with no Lines (no chip
//     select: a loopback has no device); the buffers must stay put until the callback ran
//   - the result in the callback: Bus::Outcome::ok, or failed - an RX FIFO overrun (or the
//     master's own timeout) and the received bytes cannot be trusted
//   - Bus::Queued::turn() once a loop turn: the master's timeouts
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// The board's SCK / MOSI / MISO pins and the SPI instance they belong to, 1 MHz, mode 0
// (clock idle low, sample on the rising edge), with the two DMA channels the driver moves
// frames on (ch0 transmits, ch1 receives; interrupt priority 3). The PL022 counts clk_peri
// and the divider never overshoots the requested rate.
using Bus = HW::SpiStack<1'000'000, Kvasir::Hal::ClockMode::mode0>;
using Dma = Bus::Dma;
using Spi = Bus::Queued;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Spi>;

namespace {
constexpr std::size_t length = 16;
constexpr auto        period = 1s;

// The request's set-up: mode 0, at most the bus's 1 MHz.
constexpr auto spiSetup
  = Spi::setup(Kvasir::Hal::ClockMode::mode0, Kvasir::Units::hertz(1'000'000));

// Set by the callback (the RX DMA interrupt), read by the loop: 0 nothing yet, 1 ok, 2 failed.
std::atomic<std::uint8_t> outcome{0};
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "09_spi_loopback: SPI{} SCK GPIO{} / MOSI GPIO{} / MISO GPIO{} at {} Hz, jumper MO-MI, "
      "a round every {}",
      Bus::SpiConfig::instance,
      Kvasir::Io::pinNumber(HW::Pin::spi_sck{}),
      Kvasir::Io::pinNumber(HW::Pin::spi_mosi{}),
      Kvasir::Io::pinNumber(HW::Pin::spi_miso{}),
      Bus::SpiConfig::baudRate,
      period);

    // The DMA reads and writes these while the loop goes on, so they have to outlive the
    // statement that starts the transfer. Locals of a main() that never returns do.
    std::array<std::byte, length> tx{};
    std::array<std::byte, length> rx{};

    HW::Every<Clock> tick{period};
    std::uint32_t    round    = 0;
    bool             inFlight = false;

    while(true) {
        // due() is asked only when no transfer is in flight: a round that overran its
        // period is followed by the next one at once, never by a second start on top of it.
        if(!inFlight && tick.due()) {
            ++round;

            // A fresh pattern every round so a stale rx buffer cannot pass as a match.
            for(std::size_t i = 0; i < length; ++i) {
                tx[i] = static_cast<std::byte>((round * 16 + i) & 0xFF);
            }
            rx.fill(std::byte{0});

            apply(set(HW::Pin::led{}));
            outcome.store(0, std::memory_order_relaxed);
            inFlight = Spi::submit(Spi::Request{.setup    = spiSetup,
                                                .tx       = std::span<std::byte const>{tx},
                                                .rx       = std::span<std::byte>{rx},
                                                .callback = [](Spi::Result r) {
                                                    outcome.store(r == Spi::Result::ok ? 1 : 2,
                                                                  std::memory_order_release);
                                                }});
            if(!inFlight) { UC_LOG_E("round {}: request refused", round); }
        }

        auto const result = outcome.load(std::memory_order_acquire);
        if(inFlight && result != 0) {
            inFlight = false;
            apply(clear(HW::Pin::led{}));

            if(result != 1) {
                UC_LOG_E("round {}: transfer failed (RX overrun or timeout)", round);
            } else if(rx == tx) {
                UC_LOG_I("round {}: loopback OK, {} bytes match", round, length);
            } else {
                UC_LOG_W(
                  "round {}: mismatch - sent {:#04x} {:#04x} {:#04x} {:#04x} ..., got {:#04x} "
                  "{:#04x} {:#04x} {:#04x} ... (is MO jumpered to MI?)",
                  round,
                  tx[0],
                  tx[1],
                  tx[2],
                  tx[3],
                  rx[0],
                  rx[1],
                  rx[2],
                  rx[3]);
            }
        }

        Spi::turn();
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
