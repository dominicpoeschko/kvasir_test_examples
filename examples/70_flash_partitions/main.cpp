// 70_flash_partitions: what the bootrom knows about the flash and what the QMI can ask it
// directly. At boot: the partition table (if the flash has one), the storage address a
// few runtime addresses map to, and, through the QMI's direct mode, the flash chip's JEDEC
// id, its unique id and its status register. pico-examples' flash/partition_info and
// flash/ssi_dma (the RP2040's SSI became the RP2350's QMI).
//
// What it shows
//   - Kvasir::Bootrom::getPartitionTableInfo (chip/rp_common/BootInfo.hpp): the
//     bootrom's view of the picobin partition table, with the flags that select what the
//     words after the first describe (Bootrom::PtInfoFlags), the masks of the count word
//     (Bootrom::PtInfo), and the words decoded with chip/picobin.hpp's own names:
//     PartitionPermission, PartitionFlags::HAS_ID, firstSector() / lastSector(); the walk
//     over the words is bounded by the count the bootrom returned, never by the buffer
//   - Kvasir::Bootrom::flashRuntimeToStorageAddr: the QMI's address translation
//     (a partition can be mapped at 0x10000000 while it lives elsewhere in the chip),
//     asked at every MiB mark of the board's flash
//   - Kvasir::Qmi::direct / jedecId / uniqueId / status (chip/rp_common/Qmi.hpp): the
//     flash controller as a plain SPI master, from RAM with interrupts off, since XIP is
//     off while it runs
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/picobin.hpp>
#include <chip/rp_common/Qmi.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/StaticString.hpp>
#include <string_view>
#include <utility>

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
namespace Pt      = Kvasir::Bootrom::PtInfoFlags;
namespace PtInfo  = Kvasir::Bootrom::PtInfo;
namespace Picobin = Kvasir::Picobin;

// A permission word as letters: secure r/w as s/r, non-secure as S/R, nsboot as b/B. The
// bits are picobin's own names, not positions.
struct PermissionLetter {
    Picobin::PartitionPermission permission;
    char                         letter;
};

constexpr std::array permissionLetters{
  PermissionLetter{     Picobin::PartitionPermission::sR, 's'},
  PermissionLetter{     Picobin::PartitionPermission::sW, 'r'},
  PermissionLetter{    Picobin::PartitionPermission::nsR, 'S'},
  PermissionLetter{    Picobin::PartitionPermission::nsW, 'R'},
  PermissionLetter{Picobin::PartitionPermission::nsbootR, 'b'},
  PermissionLetter{Picobin::PartitionPermission::nsbootW, 'B'},
};

// The letters as a value (a StaticString logs as a string_view), not a view into a buffer
// that the next call overwrites.
using Permissions = Kvasir::StaticString<permissionLetters.size()>;

constexpr Permissions perms(std::uint32_t w) {
    Permissions text{};
    for(auto const& [permission, letter] : permissionLetters) {
        if((w & std::to_underlying(permission)) != 0) { text.push_back(letter); }
    }
    if(text.empty()) { text.push_back('-'); }
    return text;
}

static_assert(std::string_view{perms(0)} == "-");
static_assert(std::string_view{perms(std::to_underlying(Picobin::PartitionPermission::sR)
                                     | std::to_underlying(Picobin::PartitionPermission::nsbootW))}
              == "sB");

/// The runtime address of a sector number: picobin counts the flash in 4 KB sectors from
/// the XIP base.
constexpr std::uint32_t sectorAddress(std::uint32_t sector) {
    return Kvasir::Flash::xipBase + sector * static_cast<std::uint32_t>(Kvasir::Flash::sectorSize);
}

// What a PT_INFO | LOCATION_AND_FLAGS query returns before the partitions: the echoed
// flags, the count word, the unpartitioned space's location and its flags.
constexpr std::size_t headerWords = 4;

void logPartitionTable() {
    std::array<std::uint32_t, 64> words{};
    auto const                    flags = Pt::ptInfo | Pt::locationAndFlags | Pt::id;
    auto const rc = Kvasir::Bootrom::getPartitionTableInfo(words.data(), words.size(), flags);
    if(rc < 0) {
        UC_LOG_W("get_partition_table_info failed: {}", rc);
        return;
    }
    // The bootrom says how many words it wrote; the rest of the buffer is the zeroed stack
    // and decodes to nothing.
    auto const written = static_cast<std::size_t>(rc);
    if(written < headerWords) {
        UC_LOG_W("get_partition_table_info wrote {} words, fewer than the {} of the header",
                 written,
                 headerWords);
        return;
    }
    std::size_t pos   = 1;   // words[0] echoes the flags
    auto const  count = words[pos] & PtInfo::partitionCountMask;
    bool const  hasPt = (words[pos] & PtInfo::hasPartitionTable) != 0;
    ++pos;
    auto const unpartLocation = words[pos++];
    auto const unpartPerms    = perms(words[pos++]);
    UC_LOG_I(
      "partition table: {}, {} partitions; unpartitioned space sectors {}..{} permissions {}",
      hasPt ? std::string_view{"present"} : std::string_view{"none"},
      count,
      Picobin::firstSector(unpartLocation),
      Picobin::lastSector(unpartLocation),
      unpartPerms);
    for(std::uint32_t i = 0; i < count; ++i) {
        if(pos + 1 >= written) {
            UC_LOG_W(
              "partition {}: the bootrom wrote {} words, its location and flags are past them",
              i,
              written);
            return;
        }
        auto const    location = words[pos++];
        auto const    pflags   = words[pos++];
        std::uint64_t id       = 0;
        if((pflags & Picobin::PartitionFlags::hasId) != 0) {
            if(pos + 1 >= written) {
                UC_LOG_W("partition {}: the bootrom wrote {} words, its id is past them",
                         i,
                         written);
                return;
            }
            id = words[pos] | (static_cast<std::uint64_t>(words[pos + 1]) << 32);
            pos += 2;
        }
        auto const partitionPerms = perms(pflags);
        UC_LOG_I("  partition {}: {:#010x}..{:#010x} permissions {} flags {:#010x} id {:#018x}",
                 i,
                 sectorAddress(Picobin::firstSector(location)),
                 sectorAddress(Picobin::lastSector(location) + 1),
                 partitionPerms,
                 pflags,
                 id);
    }
}

// The runtime addresses whose storage address is asked for: the XIP base and every
// megabyte mark of the board's flash after it.
constexpr std::uint32_t miB = 1U << 20;
static_assert(HW::Board::flashBytes % miB == 0,
              HW::msg("the probes are MiB marks; the flash is ",
                      HW::Board::flashBytes,
                      " bytes"));

constexpr auto probes = [] {
    std::array<std::uint32_t, HW::Board::flashBytes / miB> p{};
    for(std::size_t i = 0; i < p.size(); ++i) {
        p[i] = Kvasir::Flash::xipBase + static_cast<std::uint32_t>(i) * miB;
    }
    return p;
}();

constexpr auto blinkPeriod = 500ms;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "70_flash_partitions: the bootrom's partition table, address translation, and the QMI in "
      "direct mode");

    logPartitionTable();

    for(auto const addr : probes) {
        auto const storage = Kvasir::Bootrom::flashRuntimeToStorageAddr(addr);
        UC_LOG_I("runtime {:#010x} -> storage {:#010x}", addr, static_cast<std::uint32_t>(storage));
    }

    auto const id     = Kvasir::Qmi::jedecId();
    auto const unique = Kvasir::Qmi::uniqueId();
    auto const status = Kvasir::Qmi::status();
    UC_LOG_I(
      "flash chip: JEDEC {:#04x} {:#04x} {:#04x} ({} bytes), unique id {:#018x}, status {:#04x}",
      id.manufacturer,
      id.type,
      id.capacity,
      id.bytes(),
      unique,
      status);

    // The chip keeps executing from flash after the direct-mode excursion: the guard put
    // XIP back. A slow blink says so.
    HW::Every<Clock> blink{blinkPeriod};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
