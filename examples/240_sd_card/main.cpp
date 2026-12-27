// 240_sd_card: a microSD card in SPI mode. The card is brought up, and once every ten seconds its last
// block is read, written back unchanged and read again, so what is on the card stays as it was.
//
// What it shows
//   - Kvasir::SPI::SdCard<Spi, Clock, Cs> (kvasir_devices/.../SPI/SdCard.hpp): bring-up, single-block
//     read and write as asynchronous operations on the queued SPI master; no card, a pulled card and a
//     broken one all end in a new bring-up by the driver itself, with a pause that doubles
//   - crcChecked(): the bring-up switches the card's own CRC check on (CMD59), so a bit that turns over
//     on MOSI is SdResult::crcError and not a wrong block; crcError is the one result to start again
//   - a write is ok only after the card said so twice: it took the block, and it programmed it (CMD13)
//   - takeDone(), consuming: the outcome of an operation, once
//   - the SPI pins' pull-up on MISO (`misoPull`), which an empty socket needs to read as "no card"
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/SPI/SdCard.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

namespace HW {
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutput(Pin::led{}), makeOutputInitHigh(Pin::spi_cs{}));
};
}   // namespace HW

using Clock = HW::SystickClock;

// clk_peri / 12: a card on jumper wires; the driver itself stays at 400 kHz until the card is up.
using Bus = HW::SpiStack<12'500'000, Kvasir::Hal::ClockMode::mode0>;
using Dma = Bus::Dma;

struct SdSpiConfig : Bus::SpiConfig {
    static constexpr auto misoPull = Kvasir::Io::PullConfiguration::pullUp;
};

using Spi    = Kvasir::SPI::SPIQueued<SdSpiConfig,
                                      Clock,
                                      Dma,
                                      Kvasir::SPI::QueuedDma<Dma,
                                                             Bus::SpiDmaConfig::channelA,
                                                             Bus::SpiDmaConfig::channelB,
                                                             Bus::SpiDmaConfig::priority>>;
using Card   = Kvasir::SPI::SdCard<Spi, Clock, HW::Pin::spi_cs>;
using Result = Kvasir::SPI::SdResult;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         Dma,
                                         Spi>;

namespace {
enum class Phase : std::uint8_t { idle, read, write, readBack };

constexpr auto         roundPeriod = 10s;
constexpr std::uint8_t tries       = 3;   // of one operation, while it ends in a CRC error

using Block = std::array<std::byte, Card::blockBytes>;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("240_sd_card: CS GPIO{}, SPI{} at {} Hz, a round every {}",
             Kvasir::Io::pinNumber(HW::Pin::spi_cs{}),
             SdSpiConfig::instance,
             SdSpiConfig::baudRate,
             roundPeriod);

    Card  card{};
    Block block{};
    Block readBack{};

    Phase            phase   = Phase::idle;
    std::uint8_t     attempt = 0;
    std::uint32_t    bringUp = 0;   // the bring-up the log has told about
    std::uint32_t    round   = 0;
    HW::Every<Clock> rounds{roundPeriod};
    auto             started = Clock::now();

    // The operation of a phase, on the card's last block; also how it is started again after a CRC error.
    auto const start = [&](Phase next) {
        auto const lba = card.blocks() - 1U;
        auto const r   = next == Phase::write ? card.write(lba, block)
                       : next == Phase::read  ? card.read(lba, block)
                                              : card.read(lba, readBack);
        if(r != Result::ok) {
            UC_LOG_W("round {}: {} not started: {}", round, next, r);
            next = Phase::idle;
        }
        phase = next;
    };

    while(true) {
        Spi::turn();
        card.turn();

        if(card.up() && card.bringUps() != bringUp) {
            bringUp = card.bringUps();
            UC_LOG_I("card up ({}): {} MiB, it checks the CRC of what it receives: {}",
                     bringUp,
                     card.blocks() / 2048U,
                     card.crcChecked());
        }

        if(phase == Phase::idle) {
            if(card.ready() && rounds.due()) {
                rounds.skipTo(Clock::now());
                ++round;
                attempt = 0;
                started = Clock::now();
                apply(set(HW::Pin::led{}));
                start(Phase::read);
            }
        } else if(auto const done = card.takeDone(); done == Result::ok) {
            attempt = 0;
            switch(phase) {
            case Phase::idle:  break;
            case Phase::read:  start(Phase::write); break;
            case Phase::write: start(Phase::readBack); break;
            case Phase::readBack:
                UC_LOG_I(
                  "round {}: read, written and read back in {}: {} ({} CRC errors so far)",
                  round,
                  std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - started),
                  block == readBack ? std::string_view{"verified"} : std::string_view{"MISMATCH"},
                  card.crcErrors());
                phase = Phase::idle;
                break;
            }
        } else if(done == Result::crcError && ++attempt < tries) {
            start(phase);
        } else if(done) {
            // Nothing else to do here: a card that went away is brought up again by the driver.
            UC_LOG_W("round {}: {} failed: {}", round, phase, *done);
            phase = Phase::idle;
        }
        if(phase == Phase::idle) { apply(clear(HW::Pin::led{})); }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
