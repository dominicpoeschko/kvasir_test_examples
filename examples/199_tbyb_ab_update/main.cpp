// 199_tbyb_ab_update: A/B updates with try-before-you-buy, done by the image to itself, on a board it partitions
// itself: a corrupt upgrade, an upgrade and a downgrade. RP2350_ONLY. A tour across thirteen boots; judges itself:
// TBYB|DONE|ok=..|fail=..
//
// The board needs nothing but a flash of at least 4 MiB and this image flashed over the probe. The first boot finds no
// partition table (a probe flashes the image to flash byte 0) and installs picotool's default A/B table: it copies
// itself into partition B, then - in one RAM routine with XIP off, since it rewrites the sectors it runs from - writes
// the table into sector 0, erases A's first sector and reboots. The next flash over the probe overwrites sector 0
// again: the board is back to a plain image, the partitions' contents are left behind and ignored.
//
// P is the partition the tour starts from (B), Q the other (A). The copies are this very image with their block loop
// changed, the way `picotool seal --hash` changes it: the upgrade is sealed by Picobin::sealOf() - a second IMAGE_DEF
// appended right behind the image (TBYB, VERSION 1.0, a load map over the copy, HASH_DEF and HASH_VALUE) and the first
// block linked to it; the downgrade back is the plain image again (one IMAGE_DEF, no VERSION, so 0.0), with TBYB.
// Every flash update reboot points the boot ROM's diagnostics at the pair (partition A), and the boot after it judges
// BOOT_DIAGNOSTIC: which half launched, and whether the update's IMAGE_DEF verified.
//   1 normal boot from P: the boot ROM's table (getPartitionTableInfo, loadPartitionTable) is the one in flash; an
//     upgrade into Q whose hash is wrong by one bit - Picobin says `bad`; a flash update boot for Q;
//   2 the boot ROM refused it: P again (boot type FLASH_UPDATE); the correct upgrade into Q; a flash update for Q;
//   3 Q on trial (BOOT_INFO: partition Q, FLASH_UPDATE, buy pending): no buy, a normal reboot;
//   4 P again - an unbought TBYB image loses a normal boot whatever its version; flash update for Q again;
//   5 Q on trial: Bootrom::explicitBuy() clears TBYB in Q's flash; an upgrade, so P stays as it is; a normal reboot;
//   6 Q wins the normal boot by its version; the downgrade into P (TBYB, version 0.0); flash update for P;
//   7 P on trial: explicitBuy() - a downgrade, so the boot ROM erases Q's first sector (its version was greater);
//   8 P, the only image left; a newer table into partition table slot 1 (ids 10 and 11 tell it apart);
//   9 the boot ROM loaded slot 1's table; slot 1's table with its hash broken;
//  10 slot 0's table again; an older table into slot 1, a flash update boot of slot 1;
//  11 the flash update loaded the older table (and left slot 0's in place); a normal reboot;
//  12 slot 0's table again. DONE.
// Every partitioned boot checks Picobin::chooseAb over both partitions' IMAGE_DEFs (their hashes checked) against
// the partition the boot ROM booted, and Picobin's slot search against the boot ROM's table.
//
// What it shows
//   - Kvasir::Bootrom::rebootFlashUpdate(windowBase, diagnosticPartition) (chip/rp_common/BootromReboot.hpp): the
//     FLASH_UPDATE reboot, the boot ROM's diagnostics pointed at the pair (a regular reboot() that returns first);
//     BootInfo::diagnosticPartition, diagnosticA() / diagnosticB() and the Bootrom::Diagnostic bits it reads back.
//   - Kvasir::Picobin::sealOf<Sha::Engine>() (chip/PicobinSeal.hpp): the upgrade sealed on the board, judged by the
//     boot ROM; its hash on the chip's SHA-256 block (Kvasir::Sha256::Sha256<>, in the Startup list), a hook called
//     between its pieces (where a firmware feeds its watchdog).
//   - Picobin::walk<Sha::Engine>() and the software engine over the same upgrade, timed: the same verdict.
//   - Picobin::sealOrSoftware() and walkOrSoftware(): when the block has no digest (here: another engine holds it), once
//     more in software. An update does not hang on the block.
//   - Picobin::Walker's `hashImageDef` false: the walk of the upgrade without its hash - the same IMAGE_DEF, `unchecked`,
//     without reading the image (what a firmware reading its own partition table in a main-loop turn takes).
//   - Kvasir::Bootrom::explicitBuy() under XIP off (chip/rp_common/BootInfo.hpp) on real trials, bootInfo() /
//     trialBoot(), loadPartitionTable(), getPartitionTableInfo(), flashRuntimeToStorageAddr() in a partitioned image.
//   - Kvasir::Picobin (chip/PicobinReader.hpp): partitionTable() at compile time over picotool's table, walkFlash()
//     (the slot search) at run time, walk() over the image's own partition, Walker over the other partition with the
//     hash checked, chooseAb() predicting the boot ROM's A/B choice and the buy's erase, Sha256.
#include "Board.hpp"

#include <algorithm>
#include <array>
#include <chip/PicobinReader.hpp>
#include <chip/PicobinRules.hpp>
#include <chip/PicobinSeal.hpp>
#include <chip/rp_common/BootInfo.hpp>
#include <chip/rp_common/BootromReboot.hpp>
#include <chip/rp_common/FlashOps.hpp>
#include <chip/rp_common/Sha256.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <kvasir/Port/LinkerSymbols.hpp>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/Register/Register.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using Sha
  = Kvasir::Sha256::Sha256<>;   // the SHA-256 block: what the seal and most walks here hash with

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Sha>;

namespace {
namespace Bootrom = Kvasir::Bootrom;
namespace Pb      = Kvasir::Picobin;
using QMI         = Kvasir::Peripheral::QMI::Registers<0>;

constexpr std::uint32_t sector = Kvasir::Flash::sectorSize;

// picotool's json/default-pt.json: `picotool partition create default-pt.json pt.bin -t bin` (picotool 2.3.1; the same
// bytes as chip_rp2350/tests/picobin/data/pt_ab.bin): A sectors 2..512, B 513..1023 linked to A, hashed.
constexpr std::array<std::uint32_t, 29> partitionTableWords{
  0xffffded3U, 0x02000c0aU, 0xfc008000U, 0xfc400002U, 0xfc061001U, 0x00000000U,
  0x00000000U, 0x00004101U, 0xfc7fe201U, 0xfc061003U, 0x00000001U, 0x00000000U,
  0x00004201U, 0x00000248U, 0x00010000U, 0x01000247U, 0x00000011U, 0x0000094bU,
  0x1945cdadU, 0x6b5f9773U, 0xe2bf39bdU, 0xb243e599U, 0xab2f0e9aU, 0x4d5d6d0bU,
  0xf973050fU, 0x5ab6dadbU, 0x000019ffU, 0x00000000U, 0xab123579U};

constexpr auto partitionTableBytes = Pb::asBytes(partitionTableWords);
// the reader, at compile time, over the table this image installs: where A and B are
constexpr auto table = Pb::partitionTable(partitionTableBytes).value();
static_assert(table.count == 2 && !table.singleton);
constexpr std::array<std::uint32_t, 2> partitionStart{table.partitions[0].firstSector() * sector,
                                                      table.partitions[1].firstSector() * sector};
constexpr std::array<std::uint32_t, 2> partitionBytes{
  (table.partitions[0].lastSector() + 1U) * sector - partitionStart[0],
  (table.partitions[1].lastSector() + 1U) * sector - partitionStart[1]};
static_assert(partitionStart[0] == 0x2000U && partitionStart[1] == 0x20'1000U);
static_assert((table.partitions[1].lastSector() + 1U) * sector <= HW::Board::flashBytes,
              "the A/B table needs 4 MiB of flash");
static_assert(partitionTableBytes.size() <= 256U,
              "the RAM routine writes one page");

// The same table for slot 1 (Picobin::defaultSlotSize, flash sector 1), told apart by its partition ids 10 and 11:
// picotool's default-pt.json with those ids and the table versions 2.0 and 0.5 (picotool 2.3.1, hashed).
constexpr std::array<std::uint32_t, 29> slot1V2Words{
  0xffffded3U, 0x02000c0aU, 0xfc008000U, 0xfc400002U, 0xfc061001U, 0x0000000aU,
  0x00000000U, 0x00004101U, 0xfc7fe201U, 0xfc061003U, 0x0000000bU, 0x00000000U,
  0x00004201U, 0x00000248U, 0x00020000U, 0x01000247U, 0x00000011U, 0x0000094bU,
  0x98caec0cU, 0x8b3ecda2U, 0xdb099bcbU, 0xec8da770U, 0xcaf76a9dU, 0xc64b93bfU,
  0x41930f5bU, 0xa84e6dd0U, 0x000019ffU, 0x00000000U, 0xab123579U};
constexpr std::array<std::uint32_t, 29> slot1V05Words{
  0xffffded3U, 0x02000c0aU, 0xfc008000U, 0xfc400002U, 0xfc061001U, 0x0000000aU,
  0x00000000U, 0x00004101U, 0xfc7fe201U, 0xfc061003U, 0x0000000bU, 0x00000000U,
  0x00004201U, 0x00000248U, 0x00000005U, 0x01000247U, 0x00000011U, 0x0000094bU,
  0xc1344f42U, 0xd4781747U, 0xeedb9556U, 0xe446a052U, 0xc9bcc0cdU, 0x85369fd9U,
  0x718988beU, 0xf9515055U, 0x000019ffU, 0x00000000U, 0xab123579U};
constexpr std::uint64_t slot1FirstId = 10U;
static_assert(Pb::partitionTable(Pb::asBytes(slot1V2Words)).value().partitions[0].id
              == slot1FirstId);
static_assert(Pb::partitionTable(Pb::asBytes(slot1V05Words)).value().partitions[1].id
              == slot1FirstId + 1U);
static_assert(Pb::partitionTable(partitionTableBytes).value().partitions[0].id == 0U);
static_assert(Pb::partitionTable(Pb::asBytes(slot1V2Words)).value().partitions[1].firstSector()
                == table.partitions[1].firstSector(),
              "slot 1's table moves no partition");

// The image's block (chip/StartUp.hpp, DS 5.9.5.1): start marker, IMAGE_TYPE, LAST, link, end marker
constexpr auto& ownBlock = Kvasir::Startup::imageDef;
static_assert(ownBlock.size() == 5U && ownBlock[1] == 0x1021'0142U);
constexpr std::uint32_t            typeIndex = 1U;
constexpr std::uint32_t            linkIndex = 3U;
constexpr std::uint32_t            tbybBit   = std::uint32_t{Pb::imageTypeTbyb}
                                            << 16U;   // IMAGE_TYPE's flags: the upper half
constexpr Pb::ParsedBlock::Version upgradeVersion{.major = 1, .minor = 0};

std::uint32_t ok{};
std::uint32_t fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("TBYB|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// The tour's place, kept in .noInit across the reboots it causes (RAM is kept across a watchdog reboot while the
// TICKS watchdog generator runs, which the chip package keeps running).
struct Tour {
    static constexpr std::uint32_t magicValue = 0x7B7B'AB04U;
    static constexpr std::uint32_t noUpdate   = 2U;
    std::uint32_t                  magic;
    std::uint32_t                  step;
    std::uint32_t                  home;   // P
    std::uint32_t update;       // the partition the reboot into this boot named as flash update
    std::uint32_t slotUpdate;   // a partition table slot it named instead (its flash offset), or 0
    std::uint32_t ok;
    std::uint32_t fail;
};

[[gnu::section(".noInit")]] Tour volatile tour;

enum Step : std::uint32_t {
    install    = 0,
    badUpgrade = 1,
    upgrade    = 2,
    trialNoBuy = 3,
    back       = 4,
    buyUpgrade = 5,
    downgrade  = 6,
    buyDown    = 7,
    last       = 8,
    slotNewer  = 9,
    slotBad    = 10,
    slotUpdate = 11,
    slotAfter  = 12,
    done       = 13,
};

void save(std::uint32_t step) {
    tour.magic      = Tour::magicValue;
    tour.step       = step;
    tour.update     = Tour::noUpdate;
    tour.slotUpdate = 0U;
    tour.ok         = ok;
    tour.fail       = fail;
}

// buffers off the stack: a sector to copy, the scratch explicit_buy needs, the work area of load_partition_table,
// the table's page for the RAM routine
std::array<std::uint32_t, sector / 4>                           sectorBuffer{};
std::array<std::uint32_t, Bootrom::explicitBuyScratchBytes / 4> buyScratch{};
std::array<std::uint32_t, Bootrom::partitionWorkareaBytes / 4>  workarea{};
std::array<std::uint8_t, 256>                                   tablePage{};

std::span<std::byte const> untranslated(std::uint32_t offset,
                                        std::uint32_t bytes) {
    return {reinterpret_cast<std::byte const*>(Kvasir::Flash::xipUntranslatedBase + offset), bytes};
}

std::uint32_t imageBytes() {
    return Kvasir::Startup::linkerAddress<_LINKER_image_end_flash_>() - Kvasir::Flash::xipBase;
}

std::uint32_t ownBlockOffset() {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ownBlock.data())
                                      - Kvasir::Flash::xipBase);
}

/// Where the upgrade's second IMAGE_DEF goes: the first word after the image.
std::uint32_t appendedOffset() { return (imageBytes() + 3U) & ~3U; }

struct ReadMode {
    std::uint32_t rfmt;
    std::uint32_t rcmd;

    constexpr bool operator==(ReadMode const&) const = default;
};

ReadMode readMode() {
    return {Kvasir::Register::readWhole(QMI::M0_RFMT::FULLREGISTER),
            Kvasir::Register::readWhole(QMI::M0_RCMD::FULLREGISTER)};
}

/// Wait for the printer before anything that needs it: the lines before a reboot, a flash write (the printer reads the
/// image right after it arms: 107's note).
void waitForPrinter() {
    if(Kvasir::AnnouncedReset::waitForPrinter(3s)) {
        auto const until = Clock::now() + 500ms;
        while(Clock::now() < until) {}
    }
}

struct Patch {
    std::uint32_t offset;
    std::uint32_t value;
};

/// Copy the running image into flash from `to` on, `patches` written over the copy (words, possibly past the image);
/// the rest of the last sector erased.
void copyImage(std::uint32_t          to,
               std::span<Patch const> patches) {
    std::uint32_t end = imageBytes();
    for(auto const& p : patches) { end = std::max(end, p.offset + 4U); }
    for(std::uint32_t at = 0; at < end; at += sector) {
        std::ranges::fill(sectorBuffer, 0xffff'ffffU);
        if(at < imageBytes()) {
            std::memcpy(sectorBuffer.data(),
                        reinterpret_cast<std::byte const*>(Kvasir::Flash::xipBase + at),
                        std::min(sector, imageBytes() - at));
        }
        for(auto const& p : patches) {
            if(p.offset >= at && p.offset < at + sector) {
                sectorBuffer[(p.offset - at) / 4U] = p.value;
            }
        }
        Kvasir::Core::IrqGuard const guard{};
        Bootrom::flashErase(to + at, 1);
        Bootrom::flashWrite(to + at,
                            reinterpret_cast<std::uint8_t const*>(sectorBuffer.data()),
                            sector);
    }
}

/// The running image's bytes, from its first one (the partition's) to its end.
std::span<std::byte const> ownImage() {
    return {reinterpret_cast<std::byte const*>(Kvasir::Flash::xipBase), imageBytes()};
}

/// What copyImage() writes over the copy to make it the upgrade: the changed link and the appended block.
struct Upgrade {
    std::array<Patch, 1U + Pb::Seal::maxWords> patches{};
    std::size_t                                count{};

    [[nodiscard]] std::span<Patch const> span() const { return std::span{patches}.first(count); }
};

/// The upgrade, sealed by Picobin::sealOf() as `picotool seal --hash --major 1 --minor 0` (and TBYB) seals an image: the
/// first block linked to a second IMAGE_DEF behind the image - TBYB, VERSION 1.0, a load map over the whole copy,
/// HASH_DEF and HASH_VALUE - which links back. Hashed on the SHA-256 block, a call of ours after every piece of it.
/// `corrupt` flips one bit of the digest. nullopt: sealOf() refused.
std::optional<Upgrade> upgradePatches(bool corrupt) {
    std::uint32_t pieces{};
    auto const    start = Clock::now();
    bool          inSoftware{};
    auto const    s = Pb::sealOrSoftware<Sha::Engine>(
      ownImage(),
      {.version = upgradeVersion, .tbyb = true},
      [&pieces] { ++pieces; },
      [&inSoftware] { inSoftware = true; });
    auto const took = Clock::now() - start;
    if(!s) {
        UC_LOG_E("TBYB|SEAL|refused: error {}", static_cast<unsigned>(s.error()));
        return std::nullopt;
    }
    UC_LOG_I("TBYB|SEAL|link at {:#x}|block at {:#x}, {} words|{} pieces in {}",
             s->linkAt,
             s->blockOffset,
             s->wordCount,
             pieces,
             std::chrono::duration_cast<std::chrono::microseconds>(took));
    judge(pieces >= imageBytes() / Pb::maxReadBytes, "sealOf: the hook runs after every 4 KiB");
    judge(!inSoftware, "sealOrSoftware: hashed on the SHA-256 block");
    Upgrade out{};
    out.patches[out.count++] = Patch{s->linkAt, s->link};
    for(std::uint32_t i = 0; i < s->wordCount; ++i) {
        auto word = s->words[i];
        if(corrupt && i == s->digestAt) { word ^= 1U; }
        out.patches[out.count++] = Patch{s->blockOffset + (4U * i), word};
    }
    return out;
}

/// Write a table into partition table slot 1 (flash sector 1, between slot 0's table and partition A), its hash
/// broken by one bit when `corrupt`.
void writeSlot1(std::array<std::uint32_t,
                           29> const& words,
                bool                  corrupt) {
    std::ranges::fill(tablePage, std::uint8_t{0xff});
    std::memcpy(tablePage.data(), words.data(), sizeof(words));
    if(corrupt) { tablePage[18U * 4U] ^= 0x01U; }   // the HASH_VALUE's first byte
    Kvasir::Core::IrqGuard const guard{};
    Bootrom::flashErase(Pb::defaultSlotSize, 1);
    Bootrom::flashWrite(Pb::defaultSlotSize, tablePage.data(), tablePage.size());
}

/// The ids of the boot ROM's loaded partitions (get_partition_table_info, PT_INFO | PARTITION_ID: after the four
/// words of PT_INFO, two words of id per partition), or nullopt.
std::optional<std::array<std::uint64_t,
                         2>>
romIds() {
    std::array<std::uint32_t, 8> words{};
    auto const                   rc
      = Bootrom::getPartitionTableInfo(words.data(),
                                       words.size(),
                                       Bootrom::PtInfoFlags::ptInfo | Bootrom::PtInfoFlags::id);
    if(rc != 8) { return std::nullopt; }
    return std::array{std::uint64_t{words[4]} | (std::uint64_t{words[5]} << 32U),
                      std::uint64_t{words[6]} | (std::uint64_t{words[7]} << 32U)};
}

/// The walk of a partition from the untranslated window, its hashes on the SHA-256 block.
Pb::Walker walkPartition(std::uint32_t partition) {
    return Pb::walk<Sha::Engine>(
      untranslated(partitionStart[partition], partitionBytes[partition]),
      Pb::Window{.bytes      = partitionBytes[partition],
                 .xipAddress = Kvasir::Flash::xipBase + partitionStart[partition]});
}

/// walkPartition() while another engine holds the block: no digest from it, so the walk is made once more in software.
/// nullopt: it was not.
std::optional<Pb::ParsedBlock> walkInSoftware(std::uint32_t partition) {
    Sha::Engine holder{};
    holder.start();
    bool       inSoftware{};
    auto const walked = Pb::walkOrSoftware<Sha::Engine>(
      untranslated(partitionStart[partition], partitionBytes[partition]),
      Pb::Window{.bytes      = partitionBytes[partition],
                 .xipAddress = Kvasir::Flash::xipBase + partitionStart[partition]},
      {},
      true,
      true,
      {},
      [&inSoftware] { inSoftware = true; });
    return inSoftware ? walked.imageDef() : std::nullopt;
}

/// walkPartition(), Walker fed the boot ROM's reads one at a time and the hashes on `Engine`, with the IMAGE_DEF's hash
/// checked or not (Walker's `hashImageDef`), counting what it read and timing it: a firmware that wants the loop only
/// (its partition table, the IMAGE_DEF's place and version) skips the hash, which reads the whole image.
struct TimedWalk {
    std::optional<Pb::ParsedBlock> def;
    std::uint32_t                  bytes;
    Clock::duration                took;
};

template<Pb::HashEngine Engine>
TimedWalk timedWalk(std::uint32_t partition,
                    bool          hashImageDef) {
    auto const window = untranslated(partitionStart[partition], partitionBytes[partition]);
    auto const start  = Clock::now();
    Pb::Walker walker{
      Pb::Window{.bytes      = partitionBytes[partition],
                 .xipAddress = Kvasir::Flash::xipBase + partitionStart[partition]},
      {},
      true,
      hashImageDef
    };
    Engine        sha{};
    std::uint32_t bytes{};
    while(auto const read = walker.want()) {
        auto const [at, length] = *read;
        auto const piece = window.subspan(at, std::min<std::size_t>(length, window.size() - at));
        bytes += static_cast<std::uint32_t>(piece.size());
        walker.feed(piece, sha);
    }
    return {walker.imageDef(), bytes, Clock::now() - start};
}

/// The IMAGE_DEF the boot ROM launches from the partition this image runs from, read through its own window.
std::optional<Pb::ParsedBlock> ownImageDef(std::uint32_t partition) {
    return Pb::walk({reinterpret_cast<std::byte const*>(Kvasir::Flash::xipBase),
                     partitionBytes[partition]},
                    Kvasir::Flash::xipBase + partitionStart[partition])
      .imageDef();
}

using RomErase   = void (*)(std::uint32_t,
                            std::size_t,
                            std::uint32_t,
                            std::uint8_t);
using RomProgram = void (*)(std::uint32_t,
                            std::uint8_t const*,
                            std::size_t);
using RomReboot  = int (*)(std::uint32_t,
                           std::uint32_t,
                           std::uint32_t,
                           std::uint32_t);

// Sector 0 holds this image's vector table and first code, partition A's first sector more of it: rewritten from RAM
// with XIP off throughout, then the boot ROM's reboot (normal, NO_RETURN_ON_SUCCESS), never back into flash.
[[noreturn,
  KVASIR_RAM_FUNC_ATTRIBUTES]] void
installTable(Kvasir::Flash::XipDisabler& xip,
             RomErase                    erase,
             RomProgram                  program,
             RomReboot                   reboot,
             std::uint8_t const*         page,
             std::uint32_t               firstSectorOfA) {
    KVASIR_RAM_FUNC_MARK();
    Kvasir::Flash::XipGuard const guard{xip};
    erase(0U,
          sector,
          sector,
          0x20U);   // 20h sector erase (the block command is not used for one sector)
    program(0U, page, 256U);
    erase(firstSectorOfA, sector, sector, 0x20U);
    // REBOOT_TYPE_NORMAL; 1 ms, never 0: a reboot() with no delay does not reboot (erratum RP2350-E30)
    (void)reboot(Bootrom::RebootFlags::noReturnOnSuccess, 1U, 0U, 0U);
    while(true) {}
}

void installStep() {
    UC_LOG_I("TBYB|STEP|install|image {} bytes", imageBytes());
    judge(!Pb::partitionTable(untranslated(0, HW::Board::flashBytes)).has_value(),
          "no partition table in flash");
    judge(Pb::predictBoot(untranslated(0, HW::Board::flashBytes), Pb::bootRulesOfThisChip()).kind
            == Pb::BootPrediction::Kind::flashImage,
          "Picobin::predictBoot: the plain flash image boots");
    // A is the smaller partition (2044 KiB) and B starts behind it: an image that fits A, with room for the upgrade's
    // appended block, fits B and does not reach it
    static_assert(partitionBytes[0] <= partitionBytes[1] && partitionBytes[0] <= partitionStart[1]);
    judge(imageBytes() + 64U <= partitionBytes[0],
          "the image fits into A and B, and B lies clear of it");
    auto const own
      = Pb::walk({reinterpret_cast<std::byte const*>(Kvasir::Flash::xipBase), imageBytes()})
          .imageDef();
    judge(own.has_value() && own->offset == ownBlockOffset() && !own->tbyb && !own->version,
          "the running image: chip/StartUp.hpp's IMAGE_DEF, bought, no VERSION");
    if(fail != 0) { return; }

    copyImage(partitionStart[1], {});
    auto const copied = walkPartition(1).imageDef();
    judge(copied.has_value() && copied->offset == ownBlockOffset() && !copied->tbyb
            && !copied->rejected,
          "B holds the image");
    if(fail != 0) { return; }

    save(badUpgrade);
    tour.home = 1U;
    std::ranges::fill(tablePage, std::uint8_t{0xff});
    std::memcpy(tablePage.data(), partitionTableBytes.data(), partitionTableBytes.size());
    auto const erase   = Kvasir::RomFunctions::getRomFunctionPointer<'R', 'E', RomErase>();
    auto const program = Kvasir::RomFunctions::getRomFunctionPointer<'R', 'P', RomProgram>();
    auto const reboot  = Kvasir::RomFunctions::getRomFunctionPointer<'R', 'B', RomReboot>();
    Kvasir::Flash::XipDisabler xip{};
    UC_LOG_I("TBYB|INSTALL|partition table into sector 0, A's first sector erased, reboot");
    (void)Kvasir::AnnouncedReset::announce();
    Kvasir::Core::maskIrqs();
    installTable(xip, erase, program, reboot, tablePage.data(), partitionStart[0]);
}

/// What every partitioned boot checks: the boot ROM's table is the one in flash, the image's window is partition
/// `expected`, the boot a trial or not.
Pb::AbChoice partitionedChecks(std::uint32_t expected,
                               bool          trial) {
    auto const info = Bootrom::bootInfo();
    UC_LOG_I(
      "TBYB|BOOT|partition {}|boot type {:#04x}|tbyb_and_update {:#04x}|trial {}|diagnostics {}: A "
      "{:#06x} B "
      "{:#06x}",
      info.partition,
      info.bootType,
      info.tbybAndUpdate,
      info.trialBoot(),
      info.diagnosticPartition,
      info.diagnosticA(),
      info.diagnosticB());
    judge(info.partition == expected, "booted from the expected partition");
    judge(info.trialBoot() == trial,
          trial ? "on trial (FLASH_UPDATE, buy pending)" : "a normal boot, no trial");
    if(tour.update < Tour::noUpdate) {
        // rebootFlashUpdate(..., 0) pointed the boot ROM's diagnostics at the pair: A's flags low, B's high
        namespace D     = Bootrom::Diagnostic;
        auto const half = [&](std::uint32_t partition) {
            return partition == 0U ? info.diagnosticA() : info.diagnosticB();
        };
        auto const other = 1U - expected;
        judge(info.diagnosticPartition == 0,
              "BOOT_INFO: the diagnostics are the pair's (partition A)");
        judge((half(expected) & D::imageLaunched) != 0U && (half(other) & D::imageLaunched) == 0U,
              "BOOT_DIAGNOSTIC: launched from the partition booted, not from the other");
        judge((half(tour.update) & (D::validBlockLoop | D::validImageDef))
                == (D::validBlockLoop | D::validImageDef),
              "BOOT_DIAGNOSTIC: the update's partition holds a valid block loop and IMAGE_DEF");
        judge(((half(tour.update) & D::imageDefVerifiedOk) != 0U) == (tour.update == expected),
              tour.update == expected
                ? "BOOT_DIAGNOSTIC: the update's IMAGE_DEF verified"
                : "BOOT_DIAGNOSTIC: the refused update's IMAGE_DEF did not verify");
    }

    // get_partition_table_info, PT_INFO | LOCATION_AND_FLAGS: the flags echo, the count word, the unpartitioned
    // space's two words, then two words per partition (pico-bootrom varm_apis.c)
    std::array<std::uint32_t, 4U + (2U * Pb::maxPartitions)> words{};
    auto const rc = Bootrom::getPartitionTableInfo(words.data(),
                                                   words.size(),
                                                   Bootrom::PtInfoFlags::ptInfo
                                                     | Bootrom::PtInfoFlags::locationAndFlags);
    UC_LOG_I("TBYB|ROM_PT|rc {}|flags 0x{:08x}|count word 0x{:08x}|A 0x{:08x}|B 0x{:08x}",
             rc,
             words[0],
             words[1],
             words[4],
             words[6]);
    // the slot search the boot ROM ran, with the slot a FLASH_UPDATE reboot named
    auto const slots = Pb::walkFlash(
      untranslated(0, HW::Board::flashBytes),
      Pb::bootRulesOfThisChip(),
      tour.slotUpdate != 0U ? std::optional<std::uint32_t>{tour.slotUpdate} : std::nullopt);
    auto const flash = slots.partitionTable();
    judge(rc == 8 && (words[1] & Bootrom::PtInfo::hasPartitionTable) != 0U
            && (words[1] & Bootrom::PtInfo::partitionCountMask) == 2U,
          "the boot ROM has a table of two partitions");
    judge(flash.has_value() && flash->count == 2
            && words[4] == flash->partitions[0].permissionsAndLocation
            && words[5] == flash->partitions[0].permissionsAndFlags
            && words[6] == flash->partitions[1].permissionsAndLocation
            && words[7] == flash->partitions[1].permissionsAndFlags,
          "the table read from flash is the boot ROM's");
    auto const storage = Bootrom::flashRuntimeToStorageAddr(Kvasir::Flash::xipBase);
    judge(storage == static_cast<int>(Kvasir::Flash::xipBase + partitionStart[expected]),
          "0x10000000 is the partition's first byte");
    auto const ids = romIds();
    UC_LOG_I("TBYB|SLOTS|slot 1 searched {}|chosen slot {}|reader ids {} {}|boot ROM ids {} {}",
             slots.slot1Searched(),
             slots.slot(),
             flash ? flash->partitions[0].id.value_or(99U) : 99U,
             flash ? flash->partitions[1].id.value_or(99U) : 99U,
             ids ? (*ids)[0] : 99U,
             ids ? (*ids)[1] : 99U);
    judge(ids.has_value() && flash.has_value() && flash->partitions[0].id == (*ids)[0]
            && flash->partitions[1].id == (*ids)[1],
          "Picobin's slot search picks the table the boot ROM loaded");

    // the boot ROM's A/B choice, read back: both partitions' IMAGE_DEFs (hashes checked) and the flash update named
    auto const a = walkPartition(0).imageDef();
    auto const b = walkPartition(1).imageDef();
    auto const update
      = tour.update < Tour::noUpdate ? std::optional<unsigned>{tour.update} : std::nullopt;
    auto const choice = Pb::chooseAb(a, b, update);
    UC_LOG_I(
      "TBYB|CHOOSE|A found {} verified {}|B found {} verified {}|update {}|chosen {}|erase on buy "
      "{}",
      a.has_value(),
      a && a->verified(),
      b.has_value(),
      b && b->verified(),
      update ? static_cast<int>(*update) : -1,
      choice.chosen,
      choice.eraseOther ? static_cast<int>(*choice.eraseOther) : -1);
    judge(choice.chosen == expected, "Picobin::chooseAb picks the partition the boot ROM booted");

    // the whole flash boot, with this chip's rules (its ROM revision and OTP) and the flash update the reboot named
    std::optional<std::uint32_t> updateOffset;
    if(tour.update < Tour::noUpdate) { updateOffset = partitionStart[tour.update]; }
    if(tour.slotUpdate != 0U) { updateOffset = tour.slotUpdate; }
    auto const prediction = Pb::predictBoot(untranslated(0, HW::Board::flashBytes),
                                            Pb::bootRulesOfThisChip(),
                                            updateOffset);
    UC_LOG_I("TBYB|PREDICT|kind {}|partition {}|decided {}",
             static_cast<unsigned>(prediction.kind),
             prediction.partition ? static_cast<int>(*prediction.partition) : -1,
             prediction.decided);
    judge(prediction.kind == Pb::BootPrediction::Kind::partition && prediction.decided
            && prediction.partition == std::optional<unsigned>{info.partition},
          "Picobin::predictBoot names the partition the boot ROM booted");
    return choice;
}

void logDef(std::string_view                      what,
            std::optional<Pb::ParsedBlock> const& def) {
    UC_LOG_I("TBYB|IMAGE_DEF|{}|{}|offset {:#x}|tbyb {}|version {}.{}",
             what,
             std::string_view{def ? "found" : "none"},
             def ? def->offset : 0U,
             def && def->tbyb,
             def && def->version ? def->version->major : 0U,
             def && def->version ? def->version->minor : 0U);
}

/// The buy, with what must not change around it.
void buy() {
    auto const before = readMode();
    int        rc{};
    {
        Kvasir::Core::IrqGuard const guard{};
        rc = Bootrom::explicitBuy(buyScratch);
    }
    UC_LOG_I("TBYB|BUY|explicit_buy {}", rc);
    judge(rc == 0, "explicitBuy: 0");
    judge(readMode() == before, "the QMI reads in the image's mode after it");
}

void report() { UC_LOG_I("TBYB|DONE|ok={}|fail={}", ok, fail); }

/// Save the counts and the next step, then reboot as `how`.
template<typename Reboot>
[[noreturn]] void next(Step   step,
                       Reboot reboot) {
    save(step);
    reboot();   // each a [[noreturn]] reboot, through a lambda
    while(true) {}
}
}   // namespace

int main() {
    HW::logBoardBanner();
    waitForPrinter();

    auto const rules = Pb::bootRulesOfThisChip();
    UC_LOG_I(
      "TBYB|RULES|boot ROM A{}|slot size {}|hashed table {}|rollback required {}|single binary "
      "{}|secure {}",
      static_cast<unsigned>(rules.rom),
      rules.slotSize,
      rules.hashedPartitionTable,
      rules.rollbackRequired,
      rules.singleFlashBinary,
      rules.secure);

    std::array<std::uint32_t, 4> words{};
    (void)Bootrom::getPartitionTableInfo(words.data(), words.size(), Bootrom::PtInfoFlags::ptInfo);
    bool const partitioned = (words[1] & Bootrom::PtInfo::hasPartitionTable) != 0U;

    if(!partitioned) {
        save(install);
        installStep();
        report();   // only when the install did not reboot: a check failed
    } else {
        if(tour.magic != Tour::magicValue || tour.step == install || tour.step > done) {
            // a partitioned board without a tour (a power cycle took the RAM): start over from where it boots
            ok   = 0;
            fail = 0;
            save(badUpgrade);
            tour.home = Bootrom::bootInfo().partition;
        }
        ok                    = tour.ok;
        fail                  = tour.fail;
        std::uint32_t const p = tour.home;
        std::uint32_t const q = 1U - p;
        UC_LOG_I("TBYB|STEP|{}|P {}|Q {}", tour.step, p, q);
        auto const flashUpdate = [](std::uint32_t partition) {
            UC_LOG_I("TBYB|FLASH_UPDATE|partition {} at {:#010x}",
                     partition,
                     Kvasir::Flash::xipBase + partitionStart[partition]);
            tour.update = partition;
            // the diagnostics of the boot it starts: the pair's, keyed by its A (partition 0: B links to it)
            Bootrom::rebootFlashUpdate(Kvasir::Flash::xipBase + partitionStart[partition], 0);
        };
        auto const toQ    = [&] { flashUpdate(q); };
        auto const toP    = [&] { flashUpdate(p); };
        auto const normal = [] { Bootrom::reboot(); };

        switch(tour.step) {
        case badUpgrade:
            {
                partitionedChecks(p, false);
                int load{};
                {
                    Kvasir::Core::IrqGuard const guard{};
                    load = Bootrom::loadPartitionTable(workarea, true);
                }
                judge(load == 0, "loadPartitionTable (forced) reloads it");
                auto const own = ownImageDef(p);
                logDef("P, running", own);
                judge(own.has_value() && !own->tbyb && !own->version,
                      "P's image: bought, no VERSION");
                // an upgrade whose hash is wrong by one bit: the boot ROM must not launch it
                auto const corrupt = upgradePatches(true);
                judge(corrupt.has_value(), "Picobin::sealOf seals the running image");
                if(!corrupt) {
                    report();
                    break;
                }
                copyImage(partitionStart[q], corrupt->span());
                auto const copied = walkPartition(q).imageDef();
                logDef("Q, a corrupt upgrade", copied);
                judge(copied.has_value() && copied->tbyb
                        && copied->hash == Pb::ParsedBlock::Hash::bad,
                      "Q: the upgrade's hash does not hold");
                judge(
                  Pb::chooseAb(walkPartition(0).imageDef(), walkPartition(1).imageDef(), q).chosen
                    == p,
                  "chooseAb: a flash update of Q comes back to P");
                next(upgrade, toQ);
            }
        case upgrade:
            {
                partitionedChecks(p, false);   // the flash update of the corrupt Q was refused
                auto const sealed = upgradePatches(false);
                judge(sealed.has_value(), "Picobin::sealOf seals the running image");
                if(!sealed) {
                    report();
                    break;
                }
                copyImage(partitionStart[q], sealed->span());
                auto const copied = walkPartition(q).imageDef();
                logDef("Q, the upgrade", copied);
                judge(
                  copied.has_value() && copied->offset == appendedOffset() && copied->tbyb
                    && copied->exe && copied->hash == Pb::ParsedBlock::Hash::ok
                    && copied->version == upgradeVersion,
                  "Q: the appended IMAGE_DEF wins its loop - TBYB, version 1.0, its hash holds");
                // the same walk with the hash in software, and without the hash: the same block, version and TBYB, a
                // fraction of the reads
                auto const hashed   = timedWalk<Sha::Engine>(q, true);
                auto const software = timedWalk<Pb::Sha256>(q, true);
                auto const loop     = timedWalk<Sha::Engine>(q, false);
                UC_LOG_I(
                  "TBYB|WALK|hashed {} bytes in {}, in software in {}|without the hash {} bytes in "
                  "{}",
                  hashed.bytes,
                  std::chrono::duration_cast<std::chrono::microseconds>(hashed.took),
                  std::chrono::duration_cast<std::chrono::microseconds>(software.took),
                  loop.bytes,
                  std::chrono::duration_cast<std::chrono::microseconds>(loop.took));
                judge(hashed.def == software.def && hashed.bytes == software.bytes
                        && hashed.took < software.took,
                      "Walker on the SHA-256 block: the software walk's answer, sooner");
                judge(hashed.def.has_value() && walkInSoftware(q) == hashed.def,
                      "walkOrSoftware, the block held by another engine: the same, in software");
                judge(loop.def.has_value() && hashed.def.has_value()
                        && loop.def->offset == hashed.def->offset
                        && loop.def->version == hashed.def->version
                        && loop.def->tbyb == hashed.def->tbyb
                        && hashed.def->hash == Pb::ParsedBlock::Hash::ok
                        && loop.def->hash == Pb::ParsedBlock::Hash::unchecked,
                      "Walker without hashImageDef: the same IMAGE_DEF, its hash unchecked");
                judge(loop.bytes < hashed.bytes / 4U,
                      "Walker without hashImageDef: the image itself is not read");
                next(trialNoBuy, toQ);
            }
        case trialNoBuy:
            {
                partitionedChecks(q, true);
                auto const own = ownImageDef(q);
                judge(own.has_value() && own->tbyb && own->version == upgradeVersion,
                      "running the upgrade, TBYB");
                UC_LOG_I("TBYB|NO_BUY|a normal reboot without buying");
                next(back, normal);
            }
        case back:
            {
                partitionedChecks(p, false);
                auto const other = walkPartition(q).imageDef();
                judge(other.has_value() && other->tbyb,
                      "back on P: the unbought upgrade lost, Q still carries TBYB");
                next(buyUpgrade, toQ);
            }
        case buyUpgrade:
            {
                auto const choice = partitionedChecks(q, true);
                judge(!choice.eraseOther, "chooseAb: an upgrade, the buy erases nothing");
                buy();
                auto const own = ownImageDef(q);
                logDef("Q, bought", own);
                judge(own.has_value() && !own->tbyb && own->version == upgradeVersion,
                      "Q's TBYB bit is cleared in flash");
                judge(walkPartition(p).imageDef().has_value(),
                      "an upgrade: P's image is left as it is");
                next(downgrade, normal);
            }
        case downgrade:
            {
                partitionedChecks(q, false);
                judge(walkPartition(p).imageDef().has_value(),
                      "P is still bootable, yet Q wins by its version");
                // the downgrade: the plain image again - the first block alone, its own loop - with TBYB
                auto const b    = ownBlockOffset();
                auto const back = std::array{
                  Patch{b + 4U * linkIndex,                            0U},
                  Patch{            b + 4U, ownBlock[typeIndex] | tbybBit}
                };
                copyImage(partitionStart[p], back);
                auto const copied = walkPartition(p).imageDef();
                logDef("P, the downgrade", copied);
                judge(copied.has_value() && copied->offset == b && copied->tbyb && !copied->version,
                      "P: one IMAGE_DEF, TBYB, no VERSION");
                next(buyDown, toP);
            }
        case buyDown:
            {
                auto const choice = partitionedChecks(p, true);
                judge(choice.eraseOther == std::optional<unsigned>{q},
                      "chooseAb: a downgrade, the buy erases Q");
                buy();
                auto const own = ownImageDef(p);
                judge(own.has_value() && !own->tbyb, "P's TBYB bit is cleared in flash");
                auto const other = walkPartition(q);
                judge(other.outcome() == Pb::Walker::Outcome::noBlock,
                      "a downgrade: the boot ROM erased Q's first sector, no block there");
                next(last, normal);
            }
        case last:
            {
                partitionedChecks(p, false);
                // partition table slot 1: a newer table there wins a normal boot
                writeSlot1(slot1V2Words, false);
                judge(Pb::walkFlash(untranslated(0, HW::Board::flashBytes)).slot() == 1U,
                      "slot 1 holds a newer table: Picobin picks slot 1");
                next(slotNewer, normal);
            }
        case slotNewer:
            {
                partitionedChecks(p, false);
                judge(romIds() == std::optional{std::array<std::uint64_t, 2>{slot1FirstId, slot1FirstId + 1U}},
                      "the boot ROM loaded slot 1's table (ids 10, 11)");
                // the same table with its hash broken: slot 0 again
                writeSlot1(slot1V2Words, true);
                judge(Pb::walkFlash(untranslated(0, HW::Board::flashBytes)).slot() == 0U,
                      "slot 1's table with a bad hash: Picobin picks slot 0");
                next(slotBad, normal);
            }
        case slotBad:
            {
                partitionedChecks(p, false);
                judge(romIds() == std::optional{std::array<std::uint64_t, 2>{0U, 1U}},
                      "the boot ROM loaded slot 0's table (ids 0, 1)");
                // an older table in slot 1, booted as a flash update of slot 1: it wins anyway
                writeSlot1(slot1V05Words, false);
                judge(Pb::walkFlash(untranslated(0, HW::Board::flashBytes)).slot() == 0U
                        && Pb::walkFlash(untranslated(0, HW::Board::flashBytes),
                                         {},
                                         Pb::defaultSlotSize)
                               .slot()
                             == 1U,
                      "slot 1's older table: slot 0 normally, slot 1 on its flash update");
                save(slotUpdate);
                tour.slotUpdate = Pb::defaultSlotSize;
                UC_LOG_I("TBYB|FLASH_UPDATE|slot 1 at {:#010x}",
                         Kvasir::Flash::xipBase + Pb::defaultSlotSize);
                // the diagnostics of the slot search: slot 0 low, slot 1 high
                Bootrom::rebootFlashUpdate(Kvasir::Flash::xipBase + Pb::defaultSlotSize,
                                           Bootrom::DiagnosticPartition::slot0);
            }
        case slotUpdate:
            {
                partitionedChecks(p, false);
                judge(romIds() == std::optional{std::array<std::uint64_t, 2>{slot1FirstId, slot1FirstId + 1U}},
                      "the flash update of slot 1 loaded its older table");
                {
                    namespace D     = Bootrom::Diagnostic;
                    auto const info = Bootrom::bootInfo();
                    judge(info.diagnosticPartition == Bootrom::DiagnosticPartition::slot0,
                          "BOOT_INFO: the diagnostics are the slots'");
                    judge((info.diagnosticB() & (D::hasPartitionTable | D::chosen))
                            == (D::hasPartitionTable | D::chosen),
                          "BOOT_DIAGNOSTIC: slot 1 holds a table and was chosen");
                    judge((info.diagnosticA() & D::chosen) == 0U,
                          "BOOT_DIAGNOSTIC: slot 0 was not chosen");
                }
                auto const slot0 = Pb::walk(untranslated(0, Pb::defaultSlotSize));
                UC_LOG_I("TBYB|SLOT0|after the flash update of slot 1, slot 0's table kept {}",
                         slot0.partitionTableBlock().has_value());
                next(slotAfter, normal);
            }
        case slotAfter:
            {
                partitionedChecks(
                  p,
                  false);   // the normal boot after it: Picobin and the boot ROM agree
                save(done);
                report();
                break;
            }
        default: report(); break;
        }
    }

    while(true) {
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
