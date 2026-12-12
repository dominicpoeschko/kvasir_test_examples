// 35_dma_control_blocks: a chain of DMA transfers with no CPU in between. A control channel
// reprograms a data channel from a table of {count, address} blocks; the data channel sends
// each block to the UART's TX FIFO, then hands back to the control channel for the next,
// until a null block ends the chain and raises the interrupt. With TX jumpered to RX the
// text comes back through the UART driver and is logged. pico-examples' dma/control_blocks.
//
// What it shows
//   - Kvasir::DMA::ChannelConfig (chip/rp_common/DMA.hpp): a channel's whole CTRL word as
//     one structural value - trigger, size, increments, chainTo, irqQuiet, an address ring,
//     the sniffer - so Dma::configure<Ch, Cfg>() programs it and controlWord<Ch, Cfg>() is a
//     compile-time constant for tables of your own
//   - Dma::startControlBlocks<Ctrl, Data, DataCfg>(dest, blocks, callback): the control
//     channel writes two words (AL3 TRANS_COUNT, READ_ADDR_TRIG) per block with an
//     eight-byte ring on its write address; the data channel's chain_to points back at it
//   - the destination and the pacing request are the UART driver's own constants
//     (Uart::TxDmaTarget, Uart::TxDmaTrigger): no register address is spelled here
//   - irq_quiet: the data channel's interrupt is the null trigger at the end, not every block
//   - the text as a constexpr word table: the block count, the byte total and the time on
//     the wire at the UART's baud rate (HW::uartWireTime) all follow from it, and a
//     static_assert holds the wire time under the wait
//   - a chain like this is what a scatter-gather driver is made of
#include "AssertMessage.hpp"
#include "Board.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <algorithm>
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
#include <utility>

using namespace std::chrono_literals;

namespace HW {
struct UartConfig {
    static constexpr auto clockSpeed    = clockSpeedValue;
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

using Clock = HW::SystickClock;

// Three channels: 0 is the UART driver's own transmitter (unused here), 1 the data channel,
// 2 the control channel. The chain's completion callback is a captureless lambda.
struct DmaConfig {
    static constexpr auto numberOfChannels     = 3;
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
constexpr Dma::Channel dataChannel = Dma::Channel::ch1;
constexpr Dma::Channel ctrlChannel = Dma::Channel::ch2;

// The data channel: bytes into the UART's data register, paced by its transmit request.
constexpr Kvasir::DMA::ChannelConfig dataCfg{.trigger        = Uart::txDmaTrigger,
                                             .size           = Dma::TransferSize::size8,
                                             .incrementRead  = true,
                                             .incrementWrite = false};

// The text, one block per word. Everything below - the block count, the byte total, the
// time on the wire - is derived from this table, so adding a word changes nothing else.
constexpr std::string_view                eol = "\r\n";
constexpr std::array<std::string_view, 6> words{"Transferring ",
                                                "one ",
                                                "block ",
                                                "at ",
                                                "a ",
                                                "time.\r\n"};
static_assert(words.back().ends_with(eol),
              "the last word carries the line ending");

constexpr std::size_t totalBytes
  = std::ranges::fold_left(words, std::size_t{0}, [](std::size_t n, std::string_view w) {
        return n + w.size();
    });

// What the bytes take on the wire at the configured baud rate (8N1, rounded up). The wait
// for the chain has to be longer than that.
constexpr auto wireTime   = HW::uartWireTime(totalBytes, HW::UartConfig::baudRate);
constexpr auto chainWait  = 100ms;
constexpr auto lastByteIn = 20ms;   // the last byte is still on the wire at the chain's end
static_assert(wireTime < chainWait,
              HW::msg("the text takes ",
                      wireTime.count(),
                      " us on the wire; the chain wait must cover all of it"));

constexpr auto period = 1s;

std::span<char const> chars(std::string_view s) { return {s.data(), s.size()}; }

std::atomic<bool> chainDone{false};
}   // namespace

int main() {
    HW::logBoardBanner();

    // The table the control channel walks: one block per word and the null block that ends
    // the chain. It must outlive the chain, which a local of a main() that never returns
    // does; it is filled below because a block holds an address, which is not a compile-time
    // value.
    std::array<Kvasir::DMA::ControlBlock, words.size() + 1> blocks{};
    std::array<char, totalBytes>                            received{};

    UC_LOG_I(
      "35_dma_control_blocks: {} blocks, {} bytes ({} on the wire), data channel {} <- control "
      "channel {} -> UART{} TX",
      words.size(),
      totalBytes,
      wireTime,
      std::to_underlying(dataChannel),
      std::to_underlying(ctrlChannel),
      HW::UartConfig::instance);
    UC_LOG_I("data channel CTRL word {:#010x}", Dma::controlWord<dataChannel, dataCfg>());

    std::ranges::transform(words, blocks.begin(), [](std::string_view w) {
        return Kvasir::DMA::ControlBlock::of(chars(w));
    });
    blocks.back() = Kvasir::DMA::ControlBlock::end();

    HW::Every<Clock> tick{period};
    std::uint32_t    round = 0;

    while(true) {
        if(tick.due()) {
            ++round;

            std::optional<std::byte> stale{};
            while(Uart::receive(stale)) {}
            chainDone.store(false, std::memory_order_relaxed);
            apply(set(HW::Pin::led{}));

            auto const t0 = Clock::now();
            Dma::startControlBlocks<ctrlChannel, dataChannel, dataCfg>(
              Uart::txDmaTarget,
              std::span<Kvasir::DMA::ControlBlock const>{blocks},
              [] { chainDone.store(true, std::memory_order_release); });

            // The chain runs on its own; the loop only waits to report.
            while(!chainDone.load(std::memory_order_acquire) && Clock::now() < t0 + chainWait) {}
            auto const chainTime
              = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);

            // The loopback: what the UART received.
            std::size_t              got      = 0;
            auto const               deadline = Clock::now() + lastByteIn;
            std::optional<std::byte> b{};
            while(got < totalBytes && Clock::now() < deadline) {
                while(got < totalBytes && Uart::receive(b)) {
                    if(b) { received[got++] = static_cast<char>(*b); }
                }
            }
            apply(clear(HW::Pin::led{}));

            if(!chainDone.load(std::memory_order_relaxed)) {
                UC_LOG_W("round {}: the chain did not finish", round);
            } else if(got == 0) {
                UC_LOG_I(
                  "round {}: chain done in {}; nothing received - jumper TX to RX to see the "
                  "text",
                  round,
                  chainTime);
            } else {
                // Logged without the line ending.
                UC_LOG_I(
                  "round {}: chain done in {}, received {} bytes: {}",
                  round,
                  chainTime,
                  got,
                  std::string_view{received.data(), got > eol.size() ? got - eol.size() : got});
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
