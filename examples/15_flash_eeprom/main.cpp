// 15_flash_eeprom: settings that survive a power cycle. A boot counter and the blink period live in a
// Kvasir::Flash::CellStore over the flash's last two sectors; every boot loads them, increments the counter, changes
// the period and stores them again. Next to it the raw building block the store is made of: a checksummed record
// written with eraseAndWrite into a sector of its own and read back.
//
// What it shows
//   - Kvasir::Flash::CellStore<Region, Settings>: load(T&) (false and the defaults on a fresh chip), store(v) ->
//     Written (sequence, erased) or a CellError; one page program per boot, a sector erase every 16th, and a power
//     cut at any moment keeps the previous value (107_flash_cells tours the ring and continues this count)
//   - Kvasir::Flash::eraseAndWrite(address, bytes): erase the sector, program the bytes page by page through the boot
//     ROM's flash routines (interrupts masked while the flash is busy) - a layout of your own, erased at every write,
//     read back through Kvasir::Flash::untranslated(address)
//   - what both need of T - trivially copyable, small enough for a sector - as static_asserts
//   - a std::chrono duration inside the record: a duration<uint32_t, milli> is as trivially copyable as the bare
//     number, so the period never exists as a unitless integer
//   - a CRC-16 computed by the DMA controller's sniffer (Kvasir::DmaCrc::calcCrc) for the raw record: the DMA reads
//     the bytes past the sniff unit, which accumulates the checksum
//   - the store's cell CRC on the sniffer too: Kvasir::DmaCrc::Sniffer<Dma, ch0> named as the image's CRC engine
//     (the hook Kvasir::Crc::ImageEngines), so CellStore's default Kvasir::Crc::ImageEngine<CRC-32/ISO-HDLC> runs
//     there; the cell just written is read back and its CRC compared with the software's (Kvasir::Crc::Crc32) -
//     the same, so 107_flash_cells, which keeps the software, reads these cells and this one reads 107's
//
// Where: the store is Region<FlashBytes - 2 sectors, 2>, the raw record the 11th sector from the end - clear of what a
// board keeps when its firmware changes: i2c_testing's boot record (the 4th and 3rd) and, on a 2 MiB flash, the radio's
// networks (the 5th and 4th, common/WifiNetwork.hpp) - and far from any image these examples produce (the region's
// outsideImage() checks it at run time).
#include "AssertMessage.hpp"
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/DmaCrc.hpp>
#include <chip/rp_common/FlashRegion.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <kvasir/Net/drivers/Cyw43/Cyw43StoredNetworks.hpp>
#include <kvasir/Runtime/CellStore.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// One DMA channel for the CRCs (the sniffer's transfers poll the channel and need no callback slot).
// The interrupt priority is stated: the driver's default is 0, the highest.
struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 8;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

// The image's CRC engine: every CRC a library takes as Kvasir::Crc::ImageEngine<P> - here the store's cells - runs
// on the sniffer on ch0 where the sniffer computes P. In the Startup list it claims ch0 (the raw record's calcCrc
// runs there too, one call after the other).
using CrcEngine = Kvasir::DmaCrc::Sniffer<Dma, Dma::Channel::ch0>;

template<>
struct Kvasir::Crc::ImageEngines<Kvasir::Tag::User> {
    using type = CrcEngine;
};

// What is stored. Must be trivially copyable and comparable (an unchanged value is not stored again). Its defaults
// are what a fresh chip starts with. The period is a duration even in flash: a 32-bit rep with the unit in the type,
// so nothing between the flash and the blink loop ever handles a bare number of milliseconds.
struct Settings {
    using Period = std::chrono::duration<std::uint32_t, std::milli>;

    std::uint32_t bootCount{0};
    Period        blinkPeriod{500ms};

    bool operator==(Settings const&) const = default;
};

static_assert(std::is_trivially_copyable_v<Settings>,
              "flash holds the bytes as they are");

// The blink period a boot count selects: 200, 300 .. 800, 100 ms in turn, in the record's
// own duration type. The first, the last and the wrap-around are pinned here.
constexpr std::uint32_t periodSteps = 8;

constexpr Settings::Period periodFor(std::uint32_t bootCount) {
    return Settings::Period{100ms} * (1 + bootCount % periodSteps);
}

static_assert(periodFor(1) == 200ms,
              HW::msg("boot 1 blinks at ",
                      periodFor(1).count(),
                      " ms"));
static_assert(periodFor(periodSteps - 1) == 800ms,
              HW::msg("boot ",
                      periodSteps - 1,
                      " blinks at ",
                      periodFor(periodSteps - 1).count(),
                      " ms"));
static_assert(periodFor(periodSteps) == 100ms,
              HW::msg("boot ",
                      periodSteps,
                      " wraps to ",
                      periodFor(periodSteps).count(),
                      " ms"));

// The store: the flash's last two sectors (0x107FE000 on the Feather's 8 MiB part, 0x103FE000 on a Pico 2,
// 0x101FE000 on a Pico), 107_flash_cells' region and type - it continues this count.
constexpr std::uint32_t flashEnd = HW::Board::flashBytes;
using Region = Kvasir::Flash::Region<flashEnd - 2 * Kvasir::Flash::sectorSize, 2>;
using Store  = Kvasir::Flash::CellStore<Region, Settings>;
static_assert(Store::cellBytes == 256 && Store::totalCells == 32,
              "16 cells of one page in each of the two sectors");
static_assert(std::is_same_v<Store::Crc::Selected,
                             Kvasir::DmaCrc::SnifferEngine<Kvasir::Crc::Presets::crc32IsoHdlc,
                                                           Dma,
                                                           Dma::Channel::ch0>>,
              "the cells' CRC-32 runs on the sniffer");

// The CRC of the cell `w` names as CellStore's layout defines it (CellStore.hpp: bytes 0..11 of the header and the
// payload at +16), by the software engine, and the one stored at +12.
struct CellCrc {
    std::uint32_t stored;
    std::uint32_t software;
};

namespace {
CellCrc cellCrcOf(Kvasir::Flash::Written const& w) {
    std::uint32_t const at = Kvasir::Flash::xipBase + Region::start + w.block * Store::blockBytes
                           + w.cell * Store::cellBytes;
    std::array<std::byte, 16 + sizeof(Settings)> cell{};
    std::memcpy(cell.data(),
                reinterpret_cast<std::byte const*>(Kvasir::Flash::untranslated(at)),
                cell.size());
    CellCrc c{};
    std::memcpy(&c.stored, cell.data() + 12, sizeof c.stored);
    c.software = Kvasir::Crc::Crc32{}
                   .update(std::span<std::byte const>{cell}.first(12))
                   .update(std::span<std::byte const>{cell}.subspan(16))
                   .finish();
    return c;
}

// The raw record, the value and a CRC-16 of it: the 11th sector from the end, clear of what the board keeps (above).
constexpr std::uint32_t rawOffset  = flashEnd - 11 * Kvasir::Flash::sectorSize;
constexpr std::uint32_t rawAddress = Kvasir::Flash::xipBase + rawOffset;

using Kvasir::CYW43::StoredNetworks;
static_assert(rawOffset + Kvasir::Flash::sectorSize <= StoredNetworks::flashOffset
                || rawOffset >= StoredNetworks::flashOffset
                                  + (StoredNetworks::flashSectors * Kvasir::Flash::sectorSize),
              "eraseAndWrite would erase the networks a radio board joins");

struct Record {
    Settings      v{};
    std::uint16_t crc{};
};

static_assert(sizeof(Record) <= Kvasir::Flash::sectorSize,
              "the record has to fit one sector");

// The record's CRC-16, or why the sniffer's transfer failed (a Kvasir::DmaCrc::Failure: timeout, bus error) - never a
// stand-in value: a write without a CRC programs nothing, a read-back without one does not verify.
auto crc16(Settings const& s) {
    return Kvasir::DmaCrc::calcCrc<Kvasir::DmaCrc::CrcType::crc16, Dma, Dma::Channel::ch0>(
      std::as_bytes(std::span{std::addressof(s), 1}));
}
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         CrcEngine>;

int main() {
    HW::logBoardBanner();

    // No valid cell (first boot, or an erased region) leaves the defaults.
    Settings   settings{};
    bool const found = Store::load(settings);
    UC_LOG_I("15_flash_eeprom: store at {:#010x} ({}): boot count {}, blink period {}",
             Kvasir::Flash::xipBase + Region::start,
             found ? std::string_view{"loaded"} : std::string_view{"empty"},
             settings.bootCount,
             settings.blinkPeriod);

    ++settings.bootCount;
    settings.blinkPeriod = periodFor(settings.bootCount);

    // One page program, a sector erase only when the ring reaches a used sector. Interrupts are masked while the boot
    // ROM's flash routines run out of RAM; the log line before it is safe because RTT is memory.
    auto const t0        = Clock::now();
    auto const w         = Store::store(settings);
    auto const storeTime = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
    if(!w) {
        UC_LOG_E("store failed: CellError {}", static_cast<unsigned>(w.error()));
    } else {
        UC_LOG_I(
          "stored: boot count {}, blink period {} as sequence {} ({}, {}) - power cycle to see it "
          "stick",
          settings.bootCount,
          settings.blinkPeriod,
          w->sequence,
          storeTime,
          w->erased ? std::string_view{"erased a sector first"} : std::string_view{"no erase"});
        auto const c = cellCrcOf(*w);
        UC_LOG_I("cell CRC-32 {:#010x} (the sniffer's), software {:#010x}: {}",
                 c.stored,
                 c.software,
                 c.stored == c.software ? std::string_view{"match"} : std::string_view{"MISMATCH"});
    }

    // The raw way: erase the sector and program the record, every time - only with its CRC.
    auto const t1      = Clock::now();
    auto const written = crc16(settings);
    if(!written) {
        UC_LOG_E("eraseAndWrite: the record's CRC failed (DmaCrc::Failure {}): nothing written",
                 static_cast<unsigned>(written.error()));
    } else {
        Record const r{.v = settings, .crc = *written};
        Kvasir::Flash::eraseAndWrite(rawAddress, std::as_bytes(std::span{std::addressof(r), 1}));
        auto const rawTime
          = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t1);
        Record back{};
        std::memcpy(std::addressof(back),
                    reinterpret_cast<std::byte const*>(Kvasir::Flash::untranslated(rawAddress)),
                    sizeof back);
        // the CRC of what came back, computed again: a failed transfer here is no match either
        auto const readBack = crc16(back.v);
        bool const rawOk    = back.v == settings && readBack && back.crc == *readBack;
        UC_LOG_I("eraseAndWrite: record at {:#010x} ({}, read back {})",
                 rawAddress,
                 rawTime,
                 rawOk ? std::string_view{"ok"} : std::string_view{"FAILED"});
    }

    HW::Every<Clock> blink{settings.blinkPeriod};

    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
