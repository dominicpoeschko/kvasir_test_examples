// 72_ram_only_nuke: an image that lives in RAM and erases the flash. Loaded by the
// bootrom (a UF2 whose blocks target SRAM, dragged onto the RPI-RP2 drive) or by a debugger,
// it wipes every sector, writes an eyecatcher into the first page so picotool sees the
// erase, reads it back through XIP, blinks three times and drops back into BOOTSEL.
// pico-examples' flash/nuke.
//
// What it shows
//   - RAM_ONLY in add_example() / kvasir_executable_variants(): the chip's RAM-only
//     linker file (chip/linker/chip_ram_only.ld), everything in SRAM, no flash region;
//     the UF2 the build makes targets 0x20000000 and the bootrom loads it there
//   - why such an image: code that erases the flash cannot run from it; the bootrom's
//     flash functions used here are RAM-resident anyway, but the whole image being in RAM
//     is what makes "erase everything" safe
//   - the flash's size from the board header (HW::Board::FlashBytes, whole sectors by the
//     Board contract) and its geometry from the chip package (Kvasir::Flash::SectorSize /
//     PageSize), with the erase count derived at build time
//   - Kvasir::Bootrom::flashErase / flashWrite, each under its own interrupt guard the way
//     the chip's flash.hpp does it, and Kvasir::Bootrom::resetToUsbBoot(), which never returns
//   - the eyecatcher observed, not assumed: after the write the first page is read back
//     through the XIP window (the guard around the bootrom call flushed the cache)
#include "Board.hpp"

#include <algorithm>
#include <array>
#include <chip/rp_common/flash.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

#ifndef KVASIR_RAM_ONLY
    #error                                                                                       \
      "72_ram_only_nuke must be built RAM_ONLY: it erases the flash it would otherwise run from"
#endif

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
// The board says how much flash there is (Board.hpp's contract makes it whole sectors); the
// chip package says how it is carved up.
constexpr std::uint32_t flashBytes  = HW::Board::flashBytes;
constexpr std::size_t   sectorBytes = Kvasir::Flash::sectorSize;
constexpr std::size_t   pageBytes   = Kvasir::Flash::pageSize;
constexpr std::size_t   sectors     = flashBytes / sectorBytes;

// The first page after the erase: "NUKE" so picotool can tell an erased chip from a dead one.
constexpr std::string_view                    tag        = "NUKE";
constexpr std::array<std::uint8_t, pageBytes> eyecatcher = [] {
    std::array<std::uint8_t, pageBytes> e{};
    std::ranges::copy(tag, e.begin());
    return e;
}();
static_assert(tag.size() <= eyecatcher.size());

constexpr auto blinkHalf = 100ms;   // on, then off, for this long each

void blink(int times) {
    for(int i = 0; i < times; ++i) {
        apply(set(HW::Pin::led{}));
        Clock::delay(blinkHalf);
        apply(clear(HW::Pin::led{}));
        Clock::delay(blinkHalf);
    }
}

/// The first page as the XIP window shows it now.
std::span<std::uint8_t const> firstPage() {
    return {reinterpret_cast<std::uint8_t const*>(Kvasir::Flash::xipBase), pageBytes};
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("72_ram_only_nuke: running from RAM; erasing {} bytes of flash ({} sectors)",
             flashBytes,
             sectors);

    // One guard per bootrom call, as the chip's flash.hpp does it: the write does not have
    // to wait under the erase's mask. Interrupts are masked for the whole erase (hundreds
    // of milliseconds for a whole chip), during which SysTick's overrun counter misses its
    // ticks, so the timestamps of the lines after this one are the ones to distrust.
    {
        Kvasir::Core::IrqGuard const guard{};
        Kvasir::Bootrom::flashErase(0, sectors);
    }
    {
        Kvasir::Core::IrqGuard const guard{};
        Kvasir::Bootrom::flashWrite(0, eyecatcher.data(), eyecatcher.size());
    }

    // Observed, not assumed: the guard around the write flushed the XIP cache, so this is
    // what the flash holds.
    bool const written = std::ranges::equal(firstPage(), eyecatcher);
    if(written) {
        UC_LOG_I("erased; eyecatcher \"{}\" read back through XIP; rebooting into BOOTSEL", tag);
    } else {
        UC_LOG_C("eyecatcher not read back: first page starts {:#04x} {:#04x} {:#04x} {:#04x}",
                 firstPage()[0],
                 firstPage()[1],
                 firstPage()[2],
                 firstPage()[3]);
    }

    blink(3);
    // [[noreturn]]: the reboot request, and a watchdog reset if the bootrom ever came back
    // from it, so control never leaves main().
    Kvasir::Bootrom::resetToUsbBoot();
}

template struct Kvasir::Startup::Start<Startup>;
