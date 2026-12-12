// 56_spi_flash: an external SPI NOR flash chip (a W25Q or any part with the common command
// set). At boot the JEDEC id is read; then, once every ten seconds, a sector is erased, a
// page written with a pattern and read back, and the round trip verified. pico-examples'
// spi/spi_flash.
//
// What it shows
//   - Kvasir::SPI::NorFlash<Spi, Clock, Cs> (kvasir_devices/.../SPI/chips/NorFlash.hpp): the
//     JEDEC command set as asynchronous operations (readJedec, read, eraseSector, program)
//     on the queued SPI master: each is a sequence of frames - write enable, the command,
//     then the status register polled until the chip is done
//   - takeDone() read once per turn of the loop (it is consuming: true once per completion),
//     lastOk() for the outcome, busy() while an operation runs; a submit the driver refuses
//     is logged and the round abandoned, not waited for
//   - the shape of a flash: 256-byte pages, 4 KB sectors, erase to 0xFF before a write
//   - the bus and its DMA channels as one HW::SpiStack (common/Buses.hpp)
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/SPI/chips/NorFlash.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

namespace HW {
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutput(Pin::led{}), makeOutputInitHigh(Pin::spi_cs{}));
};
}   // namespace HW

using Clock = HW::SystickClock;

// clk_peri / 12; the 0x03 read is good to 50 MHz on most parts.
using Bus   = HW::SpiStack<12'500'000, Kvasir::Hal::ClockMode::mode0>;
using Dma   = Bus::Dma;
using Spi   = Bus::Queued;
using Flash = Kvasir::SPI::NorFlash<Spi, Clock, HW::Pin::spi_cs>;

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
enum class Phase : std::uint8_t { id, idle, erase, program, read, verify };

constexpr auto idRetryValue = 1s;    // between JEDEC reads while no chip answers
constexpr auto roundPeriod  = 10s;   // erase / program / verify
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("56_spi_flash: {} on CS GPIO{}, SPI{} at {} Hz, a round every {}",
             Flash::name,
             Kvasir::Io::pinNumber(HW::Pin::spi_cs{}),
             Bus::SpiConfig::instance,
             Bus::SpiConfig::baudRate,
             roundPeriod);

    Flash flash{};

    // The last sector of a 4 MB part... but the id says how big the chip is, so the address
    // is chosen after the id is read: the first sector of the second half.
    std::uint32_t                          target = 0;
    std::array<std::byte, Flash::pageSize> page{};
    std::array<std::byte, Flash::pageSize> readBack{};

    Phase            phase = Phase::id;
    HW::Every<Clock> idRetry{idRetryValue};
    HW::Every<Clock> rounds{roundPeriod};
    std::uint32_t    round   = 0;
    auto             started = Clock::now();

    // A submit the driver refused (the bus was booked, an operation still in flight): the
    // round is over, the LED goes back off and the next round is a fresh start.
    auto const abandon = [&](std::string_view what) {
        UC_LOG_W("round {}: {} not accepted; abandoned", round, what);
        apply(clear(HW::Pin::led{}));
        phase = Phase::idle;
    };

    while(true) {
        Spi::turn();
        flash.turn();

        // takeDone() is consuming - true once per completed operation - so it is read once
        // per turn and every phase branches on the same answer.
        bool const completed = flash.takeDone();

        switch(phase) {
        case Phase::id:
            if(completed) {
                auto const& j = flash.jedec();
                if(flash.lastOk() && flash.answering()) {
                    target = static_cast<std::uint32_t>(j.bytes() / 2);
                    UC_LOG_I("JEDEC id {:#04x} {:#04x} {:#04x}: {} bytes; test sector at {:#x}",
                             j.manufacturer,
                             j.type,
                             j.capacity,
                             j.bytes(),
                             target);
                    phase = Phase::idle;
                } else {
                    UC_LOG_W("no flash answered (id {:#04x} {:#04x} {:#04x}); retrying",
                             j.manufacturer,
                             j.type,
                             j.capacity);
                }
            } else if(!flash.busy() && idRetry.due()) {
                // A refused submit is nothing to handle: the next try is one IdRetry away.
                (void)flash.readJedec();
            }
            break;

        case Phase::idle:
            if(rounds.due()) {
                // A round's length is the chip's (a failing part runs into the driver's
                // timeouts): the next one starts a full period after this one, no catch-up.
                rounds.skipTo(Clock::now());
                ++round;
                for(std::size_t i = 0; i < page.size(); ++i) {
                    page[i] = static_cast<std::byte>((i * 3U + round * 17U) & 0xFFU);
                }
                apply(set(HW::Pin::led{}));
                started = Clock::now();
                if(flash.eraseSector(target)) {
                    phase = Phase::erase;
                } else {
                    abandon("erase");
                }
            }
            break;

        case Phase::erase:
            if(completed) {
                auto const eraseTime
                  = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started);
                UC_LOG_I("round {}: sector erased in {} ({})",
                         round,
                         eraseTime,
                         flash.lastOk() ? std::string_view{"ok"} : std::string_view{"FAILED"});
                started = Clock::now();
                if(flash.program(target, std::span<std::byte const>{page})) {
                    phase = Phase::program;
                } else {
                    abandon("program");
                }
            }
            break;

        case Phase::program:
            if(completed) {
                auto const programTime
                  = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - started);
                UC_LOG_I("page programmed in {} ({})",
                         programTime,
                         flash.lastOk() ? std::string_view{"ok"} : std::string_view{"FAILED"});
                readBack.fill(std::byte{0});
                if(flash.read(target, std::span<std::byte>{readBack})) {
                    phase = Phase::read;
                } else {
                    abandon("read");
                }
            }
            break;

        case Phase::read:
            if(completed) { phase = Phase::verify; }
            break;

        case Phase::verify:
            {
                bool const same = flash.lastOk() && readBack == page;
                UC_LOG_I("read back {} bytes: {} (status {:#04x})",
                         readBack.size(),
                         same ? std::string_view{"verified"} : std::string_view{"MISMATCH"},
                         flash.status());
                apply(clear(HW::Pin::led{}));
                phase = Phase::idle;
            }
            break;
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
