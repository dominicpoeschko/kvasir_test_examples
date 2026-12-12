// 71_otp: the one-time-programmable memory. At boot the bootrom's OTP access function
// reads the chip id rows (ECC), a block of the user area both raw and ECC-decoded, and
// the security-relevant flags and page locks; the write path is here too, behind a
// switch that is off, because a written OTP bit stays written. pico-examples' otp/hello_otp.
//
// What it shows
//   - Kvasir::Bootrom::otpAccess (chip/rp_common/BootInfo.hpp): the bootrom's
//     accessor with its row / WRITE / ECC flags (Bootrom::OtpCmd) and the row numbers it
//     names (Bootrom::Otp::Rows: ChipId, UserBase); ECC reads hand back two bytes per row,
//     raw reads four (24 bits of a 32-bit word). The byte buffers are sized from a row
//     count at compile time and turned into rows with std::bit_cast, no shifting
//   - Kvasir::criticalFlags() / otpPageLocks() (existing): secure boot, debug disable,
//     the boot architecture, glitch detection, and which of the key pages are locked
//   - the difference between ECC and raw: an ECC row is 16 bits with a Hamming code and a
//     bit-repair-by-polarity scheme, a raw row 24 bits as they are
//   - why writing is switched off: rows 0x400 on are the user area, and a test that
//     writes them once has written them for the life of the chip
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <bit>
#include <chip/rp_common/SerialNumber.hpp>
#include <chrono>
#include <cstdint>
#include <expected>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
namespace Otp = Kvasir::Bootrom::OtpCmd;

// The rows this example reads: the chip id (four ECC rows at the bottom of the array) and
// the first eight of the user area. Row numbers are the bootrom's (Otp::Rows).
constexpr std::uint32_t chipIdRow  = Kvasir::Bootrom::Otp::Rows::chipId;
constexpr std::size_t   chipIdRows = 4;
constexpr std::uint32_t userRow    = Kvasir::Bootrom::Otp::Rows::userBase;
constexpr std::size_t   userRows   = 8;

static_assert((chipIdRow & ~Otp::rowMask) == 0 && (userRow & ~Otp::rowMask) == 0,
              "a row number lives in the command word's ROW_MASK");

// What the bootrom hands back per row, and how a raw word is masked to its 24 bits.
constexpr std::size_t   eccBytesPerRow = 2;
constexpr std::size_t   rawBytesPerRow = 4;
constexpr std::uint32_t rawRowMask     = 0x00FF'FFFF;

// The bit_casts below read the bootrom's little-endian byte pairs and quads as words.
static_assert(std::endian::native == std::endian::little);

// Set to true, rebuild, and the example burns "Kvasir" into ECC rows 0x400..0x402 once.
// Irreversible.
constexpr bool writeUserRows = false;

// The bootrom's return code when a read failed; 0 is success.
using OtpError = int;

/// `Rows` ECC-decoded rows from `firstRow`, 16 bits each.
template<std::size_t Rows>
std::expected<std::array<std::uint16_t,
                         Rows>,
              OtpError>
readEcc(std::uint32_t firstRow) {
    std::array<std::uint8_t, Rows * eccBytesPerRow> bytes{};
    auto const rc = Kvasir::Bootrom::otpAccess(bytes.data(),
                                               static_cast<std::uint32_t>(bytes.size()),
                                               firstRow | Otp::ecc);
    if(rc != 0) { return std::unexpected{rc}; }
    return std::bit_cast<std::array<std::uint16_t, Rows>>(bytes);
}

/// `Rows` raw rows from `firstRow`, the 24 bits of each in a 32-bit word.
template<std::size_t Rows>
std::expected<std::array<std::uint32_t,
                         Rows>,
              OtpError>
readRaw(std::uint32_t firstRow) {
    std::array<std::uint8_t, Rows * rawBytesPerRow> bytes{};
    auto const rc = Kvasir::Bootrom::otpAccess(bytes.data(),
                                               static_cast<std::uint32_t>(bytes.size()),
                                               firstRow);
    if(rc != 0) { return std::unexpected{rc}; }
    auto words = std::bit_cast<std::array<std::uint32_t, Rows>>(bytes);
    for(auto& w : words) { w &= rawRowMask; }
    return words;
}

constexpr auto blinkPeriod = 500ms;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("71_otp: the OTP through the bootrom");

    // The chip id, 64 bits over four ECC rows.
    if(auto const id = readEcc<chipIdRows>(chipIdRow)) {
        UC_LOG_I("chip id rows {:#05x}..{:#05x}: {:04x} {:04x} {:04x} {:04x}",
                 chipIdRow,
                 chipIdRow + chipIdRows - 1,
                 (*id)[0],
                 (*id)[1],
                 (*id)[2],
                 (*id)[3]);
    } else {
        UC_LOG_W("chip id read failed: rc {}", id.error());
    }

    // The user area: raw (24 bits each) and ECC-decoded (16 bits each).
    {
        auto const raw = readRaw<userRows>(userRow);
        auto const ecc = readEcc<userRows>(userRow);
        if(raw && ecc) {
            for(std::size_t i = 0; i < userRows; ++i) {
                UC_LOG_I("row {:#05x}: raw {:#08x}, ecc {:#06x}",
                         userRow + i,
                         (*raw)[i],
                         (*ecc)[i]);
            }
        } else {
            UC_LOG_W("user rows {:#05x}.. read failed: raw rc {}, ecc rc {}",
                     userRow,
                     raw ? 0 : raw.error(),
                     ecc ? 0 : ecc.error());
        }
    }

    // What the bootrom reads before anything else.
    {
        auto const flags = Kvasir::criticalFlags();
        auto const locks = Kvasir::otpPageLocks();
        UC_LOG_I(
          "critical flags: secure boot {}, debug disabled {}, secure debug disabled {}, boot arch "
          "{}, glitch detector {}",
          flags.secureBootEnabled,
          flags.debugDisable,
          flags.secureDebugDisable,
          flags.bootArch == Kvasir::BootArch::arm ? std::string_view{"ARM"}
                                                  : std::string_view{"RISC-V"},
          flags.glitchDetectorEnabled);
        UC_LOG_I("page locks: 1 {}, 2 {}, 29 {}, 30 {}, 31 {}",
                 locks.page1,
                 locks.page2,
                 locks.page29,
                 locks.page30,
                 locks.page31);
        if(auto const serial = Kvasir::whiteLabelSerialNumber()) {
            UC_LOG_I("white-label USB serial: {}",
                     std::string_view{serial->data(), serial->size()});
        } else {
            UC_LOG_I("no white-label USB serial in OTP");
        }
    }

    if constexpr(writeUserRows) {
        std::array<std::uint8_t, 6> text{'K', 'v', 'a', 's', 'i', 'r'};
        static_assert(sizeof(text) % eccBytesPerRow == 0, "ECC writes are whole rows");
        auto const rc = Kvasir::Bootrom::otpAccess(text.data(),
                                                   static_cast<std::uint32_t>(text.size()),
                                                   userRow | Otp::ecc | Otp::write);
        UC_LOG_W("wrote {} bytes to rows {:#05x}..: rc {}", text.size(), userRow, rc);
    }

    HW::Every<Clock> blink{blinkPeriod};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
