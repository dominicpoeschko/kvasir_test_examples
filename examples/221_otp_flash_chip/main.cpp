// 221_otp_flash_chip: the flash and the OTP as code outside a Flash::Region reaches them - a firmware writing its A/B
// partner, a RAM image working on a chip's flash, a loader reading configuration rows.
//
// What it shows
//   - Kvasir::Flash::Chip (chip_rp_common FlashChip.hpp): the whole flash by flash byte offset. eraseSector() and
//     program() go through the boot ROM with interrupts masked; read() goes through the untranslated, uncached XIP
//     window, so it sees what the ROM just wrote. timingTrusted() says whether the XIP timing fits the clock (a read
//     back would be shifted otherwise). What may be written, and the read-back, are the caller's: done here
//   - Kvasir::Otp (chip_rp_common OtpAccess.hpp): readEcc() and readRaw() through the boot ROM's otp_access (the same
//     words Bootrom::otpAccess gives, 71_otp), readRawWindow() / readLockRowsByWindow() for the lock rows through the
//     raw read window, softLockSecure() / tightenSoftLock() on SW_LOCKn, keysValid() (OTP KEY_VALID: the access keys
//     enrolled, read without touching page 61)
//   - a soft lock only tightens and lasts until the OTP block's next reset (which resets the processors too): page 16
//     (the first user page, rows 0x400-0x43f) made inaccessible to Secure code, after which otp_access refuses its
//     rows; its lock row still reads through the raw window
//   - nothing is written to the OTP: a written bit stays written for the life of the chip
//
// Judges itself: OTPCHIP|DONE|ok=..|fail=..
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/FlashChip.hpp>
#include <chip/rp_common/OtpAccess.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>

using Clock = HW::TimerClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using namespace std::chrono_literals;
using Chip = Kvasir::Flash::Chip;

// the ninth sector from the flash's end (15, 107: the last two and the fifth; i2c_testing the fourth and third; 204,
// 206, 211 the sixth, seventh and eighth)
constexpr std::uint32_t sector = HW::Board::flashBytes - 9 * Chip::sectorBytes;
static_assert(sector % Chip::sectorBytes == 0,
              "Flash::Chip::eraseSector takes a sector-aligned offset");
static_assert(Chip::sectorBytes == 4096 && Chip::pageBytes == 256,
              "the erase and program units of the QSPI flash (flash.hpp sectorSize, pageSize)");

// the first user page and its rows (RP2350 datasheet 13.10: PAGE16_LOCK0 at 0xfa0 is the lock row of rows 0x400-0x43f)
constexpr std::size_t   userPage     = 16;
constexpr std::uint16_t userPageRow  = 0x0400;
constexpr std::uint16_t userLockRow  = Kvasir::Otp::lockRowsFirst + (2 * userPage);
constexpr std::uint8_t  inaccessible = 3;   // SW_LOCKn.SEC: 3, inaccessible for Secure code (13.9)
constexpr auto          chipIdRow  = static_cast<std::uint16_t>(Kvasir::Bootrom::Otp::Rows::chipId);
constexpr std::size_t   chipIdRows = 4;
static_assert(userLockRow == 0x0FA0,
              "PAGE16_LOCK0 (RP2350 datasheet 13.10)");
static_assert(Kvasir::Bootrom::Otp::Rows::userBase == userPageRow,
              "page 16 is where the user rows begin");

std::uint32_t ok{};
std::uint32_t fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("OTPCHIP|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// the printer reads the whole image right after a reset or flash: no flash write until it is done (kvasir-chip-rp
// flash-xip.md: a write into that read left the QMI stuck)
void waitForPrinterRead() {
    static_cast<void>(Kvasir::AnnouncedReset::waitForPrinter(3'000'000));
    auto const until = Clock::now() + 500ms;
    while(Clock::now() < until) {}
}

std::array<std::uint8_t, Chip::sectorBytes> written{};
std::array<std::uint8_t, Chip::sectorBytes> readBack{};

bool all(std::span<std::uint8_t const> bytes,
         std::uint8_t                  value) {
    for(auto const b : bytes) {
        if(b != value) { return false; }
    }
    return true;
}

void flashChip() {
    judge(Chip::timingTrusted(),
          "timingTrusted(): the XIP timing fits clk_sys, a read back can be trusted");

    Chip::eraseSector(sector);
    Chip::read(sector, readBack);
    judge(all(readBack, 0xFF),
          "eraseSector(): the sector reads erased (0xFF) through the uncached window");

    // two pages: the first whole, the second its first half (the rest 0xFF programs nothing)
    for(std::size_t i = 0; i != written.size(); ++i) {
        written[i] = static_cast<std::uint8_t>((i * 13U) + 7U);
    }
    std::array<std::uint8_t, 2 * Chip::pageBytes> twoPages{};
    for(std::size_t i = 0; i != twoPages.size(); ++i) {
        twoPages[i] = i < Chip::pageBytes + (Chip::pageBytes / 2) ? written[i] : std::uint8_t{0xFF};
    }
    Chip::program(sector, twoPages);
    Chip::read(sector, std::span{readBack}.first(twoPages.size()));
    judge(std::ranges::equal(std::span{readBack}.first(twoPages.size()), twoPages),
          "program(): two pages read back as written, the second half-page still erased");

    std::array<std::uint8_t, 8> mid{};
    Chip::read(sector + 300, mid);
    judge(std::ranges::equal(mid, std::span{written}.subspan(300, mid.size())),
          "read(): from an offset in the middle of a page");

    // the rest of the sector at once: 14 pages in one program()
    Chip::program(sector + (2 * Chip::pageBytes), std::span{written}.subspan(2 * Chip::pageBytes));
    Chip::read(sector, readBack);
    judge(std::ranges::equal(std::span{readBack}.subspan(2 * Chip::pageBytes),
                             std::span{written}.subspan(2 * Chip::pageBytes)),
          "program(): fourteen pages in one call");
    UC_LOG_I("OTPCHIP|FLASH|sector {:#010x}|first bytes {:#04x} {:#04x} {:#04x}",
             sector,
             readBack[0],
             readBack[1],
             readBack[2]);
}

void otp() {
    // the chip id through Otp::readEcc and through the boot ROM call 71_otp makes: the same words
    std::array<std::uint8_t, 2 * chipIdRows> ids{};
    judge(Kvasir::Otp::readEcc(chipIdRow, ids), "readEcc(): the four chip id rows");
    alignas(4) std::array<std::uint8_t, 2 * chipIdRows> rom{};
    auto const romAnswer = Kvasir::Bootrom::otpAccess(rom.data(),
                                                      static_cast<std::uint32_t>(rom.size()),
                                                      chipIdRow | Kvasir::Bootrom::OtpCmd::ecc);
    judge(romAnswer == 0 && ids == rom, "readEcc(): the bytes Bootrom::otpAccess gives");
    auto const id0 = Kvasir::Otp::readEcc(chipIdRow);
    judge(id0.has_value() && *id0 == static_cast<std::uint16_t>(ids[0] | (ids[1] << 8U)),
          "readEcc(row): one row, low byte first");
    UC_LOG_I("OTPCHIP|CHIPID|{:#06x} {:#06x} {:#06x} {:#06x}",
             static_cast<std::uint16_t>(ids[0] | (ids[1] << 8U)),
             static_cast<std::uint16_t>(ids[2] | (ids[3] << 8U)),
             static_cast<std::uint16_t>(ids[4] | (ids[5] << 8U)),
             static_cast<std::uint16_t>(ids[6] | (ids[7] << 8U)));

    // the lock row of page 16 both ways while nothing hides it: the same 24 bits
    auto const lockByRom    = Kvasir::Otp::readRaw(userLockRow);
    auto const lockByWindow = Kvasir::Otp::readRawWindow(userLockRow);
    judge(lockByRom.has_value() && *lockByRom == lockByWindow,
          "readRaw() and readRawWindow(): page 16's lock row, the same 24 bits");
    judge(Kvasir::Otp::readLockRowsByWindow(userLockRow) == lockByWindow,
          "readLockRowsByWindow(): a lock row through the window");
    judge(Kvasir::Otp::readLockRowsByWindow(chipIdRow) == Kvasir::Otp::readRaw(chipIdRow),
          "readLockRowsByWindow(): any other row through otp_access");
    // the access keys valid at the OTP block's last reset (OTP KEY_VALID), without a read of page 61: logged, the
    // chip's own enrolment is no fact of this example
    UC_LOG_I("OTPCHIP|KEYS|KEY_VALID {:#04x}: one bit a valid key of page 61",
             Kvasir::Otp::keysValid());

    // a soft lock: page 16 inaccessible to Secure code until the OTP block's next reset
    auto const before    = Kvasir::Otp::softLockSecure(userPage);
    auto const rowBefore = Kvasir::Otp::readRaw(userPageRow);
    UC_LOG_I("OTPCHIP|SOFTLOCK|page {}|SEC {} before|row {:#05x} {}",
             userPage,
             before,
             userPageRow,
             std::string_view{rowBefore ? "readable" : "refused"});
    judge(rowBefore.has_value(), "readRaw(): a user row reads while its page is not locked");
    Kvasir::Otp::tightenSoftLock(userPage, inaccessible, 0);
    judge(Kvasir::Otp::softLockSecure(userPage) == inaccessible,
          "tightenSoftLock(): SW_LOCK16.SEC reads 3 now");
    judge(!Kvasir::Otp::readRaw(userPageRow).has_value(), "and otp_access refuses page 16's rows");
    Kvasir::Otp::tightenSoftLock(userPage, 0, 0);
    judge(Kvasir::Otp::softLockSecure(userPage) == inaccessible,
          "a looser value written changes nothing: the hardware ORs it in");
    judge(Kvasir::Otp::readLockRowsByWindow(userLockRow) == lockByWindow,
          "the lock row still reads through the raw window (under page 62's locks)");
    judge(Kvasir::Otp::softLockSecure(userPage + 1) == Kvasir::Otp::softLockSecure(userPage + 2),
          "the pages beside it as they were");
}
}   // namespace

int main() {
    HW::logBoardBanner();
    waitForPrinterRead();
    flashChip();
    otp();
    UC_LOG_I("OTPCHIP|DONE|ok={}|fail={}", ok, fail);
    HW::Every<Clock> blink{500ms, Clock::now() + 500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
