// 198_boot_locks: the RP2350 boot ROM's boot locks around the ROM calls that check them, load_partition_table, and the
// boot ROM's block walk read back from the image's own flash (chip/PicobinReader.hpp). RP2350_ONLY. Judges itself:
// BOOTLOCKS|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Bootrom::BootLockGuard<BootLock::x> (chip/rp_common/BootLock.hpp): claims BOOTRAM BOOTLOCKn for its
//     scope, held() says whether it got it, a nested guard of the same lock does not; bootLockCheckingOn().
//   - With lock checking turned on (lock 7 claimed, as a pico-sdk boot stage leaves it): a raw ROM call
//     (RomFunctions::getPartitionTableInfo / otpAccess) answers BOOTROM_ERROR_LOCK_REQUIRED (-19), the Bootrom::
//     wrappers take the lock and succeed - getPartitionTableInfo, otpAccess, loadPartitionTable, explicitBuy.
//   - Kvasir::Bootrom::loadPartitionTable(workarea, forceReload): the ROM rescans the flash in serial 03h, with XIP
//     off around it - the QMI's read mode (continuous EBh) is the same before and after, and so after explicitBuy().
//   - Kvasir::Picobin::walk / launchedImageDef / Walker (chip/PicobinReader.hpp) over the image's own flash: the
//     IMAGE_DEF found is the one chip/StartUp.hpp writes (Kvasir::Startup::imageDef), an executable, bought, not
//     rejected; no partition table, as get_partition_table_info says; Walker fed the boot ROM's reads one at a time
//     (the shape of a PICOBOOT client) ends where the walk over memory does.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/PicobinReader.hpp>
#include <chip/PicobinRules.hpp>
#include <chip/rp_common/BootInfo.hpp>
#include <chip/rp_common/BootLock.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/Register/Register.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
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
namespace Bootrom = Kvasir::Bootrom;
namespace Pb      = Kvasir::Picobin;
using QMI         = Kvasir::Peripheral::QMI::Registers<0>;

constexpr int lockRequired = -19;   // BOOTROM_ERROR_LOCK_REQUIRED (RP2350 datasheet 5.4.3)

std::uint32_t ok{};
std::uint32_t fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("BOOTLOCKS|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

struct ReadMode {
    std::uint32_t rfmt;
    std::uint32_t rcmd;
    std::uint32_t timing;

    constexpr bool operator==(ReadMode const&) const = default;
};

ReadMode readMode() {
    return {Kvasir::Register::readWhole(QMI::M0_RFMT::FULLREGISTER),
            Kvasir::Register::readWhole(QMI::M0_RCMD::FULLREGISTER),
            Kvasir::Register::readWhole(QMI::M0_TIMING::FULLREGISTER)};
}

/// get_partition_table_info's count word, or the negative error
int romPartitionInfo(std::uint32_t& countWord) {
    std::array<std::uint32_t, 4> words{};
    auto const                   rc
      = Bootrom::getPartitionTableInfo(words.data(), words.size(), Bootrom::PtInfoFlags::ptInfo);
    countWord = words[1];
    return rc;
}

/// The flash as the boot ROM's flash scan sees it: from byte 0, untranslated (Flash::xipUntranslatedBase).
std::span<std::byte const> flash() {
    return {reinterpret_cast<std::byte const*>(Kvasir::Flash::xipUntranslatedBase),
            HW::Board::flashBytes};
}

/// Walker fed one read at a time, each copied out of flash as a client would receive it.
Pb::Walker walkInReads(std::uint32_t& reads) {
    Pb::Walker                              walker{HW::Board::flashBytes};
    Pb::Sha256                              sha{};   // the walk's engine, the same for every feed
    std::array<std::byte, Pb::maxReadBytes> piece{};
    while(auto const read = walker.want()) {
        auto const [at, length] = *read;
        std::memcpy(piece.data(), flash().data() + at, length);
        walker.feed(std::span{piece}.first(length), sha);
        ++reads;
    }
    return walker;
}

// {done, ok, fail}: the result where a release image (no log) can be read (kvasir_bench.py peek); zero-initialised, so
// in .bss where peek finds it
constexpr std::uint32_t resultDone = 0x600D'D0E5U;

struct Result {
    std::uint32_t volatile done;
    std::uint32_t volatile ok;
    std::uint32_t volatile fail;
};

[[gnu::used]] Result bootLocksResult{};

// the work areas the ROM calls need, word aligned, off the stack
std::array<std::uint32_t, Bootrom::partitionWorkareaBytes / 4>  workarea{};
std::array<std::uint32_t, Bootrom::explicitBuyScratchBytes / 4> buyScratch{};
}   // namespace

int main() {
    HW::logBoardBanner();

    // ---- boot locks
    judge(!Bootrom::bootLockCheckingOn(), "lock checking is off after a Kvasir boot");
    {
        Bootrom::BootLockGuard<Bootrom::BootLock::sha256> const outer{};
        judge(outer.held(), "a guard claims the SHA-256 lock");
        Bootrom::BootLockGuard<Bootrom::BootLock::sha256> const inner{};
        judge(!inner.held(), "a nested guard of the same lock does not");
    }
    {
        Bootrom::BootLockGuard<Bootrom::BootLock::sha256> const again{};
        judge(again.held(), "and the lock is free again after the guard");
    }

    // ---- with checking on, as a pico-sdk boot stage leaves it
    // A printer reads the whole image right after it arms; a flash operation then can wedge the QMI (107's note).
    if(Kvasir::AnnouncedReset::waitForPrinter(3s)) {
        auto const until = Clock::now() + 500ms;
        while(Clock::now() < until) {}
    }
    auto const modeBefore = readMode();
    UC_LOG_I("BOOTLOCKS|MODE|M0_RFMT 0x{:08x}|M0_RCMD 0x{:08x}|M0_TIMING 0x{:08x}",
             modeBefore.rfmt,
             modeBefore.rcmd,
             modeBefore.timing);
    {
        Bootrom::BootLockGuard<Bootrom::BootLock::enable> const checking{};
        judge(checking.held() && Bootrom::bootLockCheckingOn(), "lock 7 claimed: checking on");

        std::array<std::uint32_t, 4> words{};
        auto const raw = Kvasir::RomFunctions::getPartitionTableInfo(words.data(),
                                                                     words.size(),
                                                                     Bootrom::PtInfoFlags::ptInfo);
        UC_LOG_I("BOOTLOCKS|RAW|get_partition_table_info {}", raw);
        judge(raw == lockRequired, "a raw get_partition_table_info answers LOCK_REQUIRED");
        std::uint32_t countWord{};
        judge(romPartitionInfo(countWord) >= 2,
              "Bootrom::getPartitionTableInfo takes the lock and answers");

        std::array<std::uint32_t, 2> chipId{};   // OTP rows 0, 1: CHIPID0/1, raw (13.6)
        auto const                   rawOtp
          = Kvasir::RomFunctions::otpAccess(reinterpret_cast<std::uint8_t*>(chipId.data()),
                                            sizeof(chipId),
                                            Bootrom::Otp::Rows::chipId);
        judge(rawOtp == lockRequired, "a raw otp_access answers LOCK_REQUIRED");
        auto const otp = Bootrom::otpAccess(reinterpret_cast<std::uint8_t*>(chipId.data()),
                                            sizeof(chipId),
                                            Bootrom::Otp::Rows::chipId);
        UC_LOG_I("BOOTLOCKS|OTP|rc {}|CHIPID0 0x{:06x}|CHIPID1 0x{:06x}",
                 otp,
                 chipId[0] & 0xffffffU,
                 chipId[1] & 0xffffffU);
        judge(otp == 0, "Bootrom::otpAccess takes the lock and reads");

        int load{};
        {
            Kvasir::Core::IrqGuard const guard{};
            load = Bootrom::loadPartitionTable(workarea, true);
        }
        UC_LOG_I("BOOTLOCKS|LOAD|load_partition_table {}", load);
        judge(load == 0, "Bootrom::loadPartitionTable (forced) takes the lock and loads");
        judge(readMode() == modeBefore, "the QMI reads in the image's mode again after it");

        int buy{};
        {
            Kvasir::Core::IrqGuard const guard{};
            buy = Bootrom::explicitBuy(buyScratch);
        }
        judge(buy == 0, "Bootrom::explicitBuy on an image that is no trial: 0");
        judge(readMode() == modeBefore, "and the QMI's mode is the image's after it too");
    }
    judge(!Bootrom::bootLockCheckingOn(), "checking off again with lock 7 released");

    std::uint32_t countWord{};
    auto const    info = romPartitionInfo(countWord);
    UC_LOG_I("BOOTLOCKS|ROM_PT|rc {}|count word 0x{:08x}", info, countWord);
    bool const romHasTable = info >= 2 && (countWord & Bootrom::PtInfo::hasPartitionTable) != 0U;

    // ---- the boot ROM's walk, read back from flash
    auto const whole = Pb::walk(flash());
    auto const def   = whole.imageDef();
    auto const own
      = reinterpret_cast<std::uintptr_t>(Kvasir::Startup::imageDef.data()) - Kvasir::Flash::xipBase;
    UC_LOG_I(
      "BOOTLOCKS|WALK|outcome {}|first block {:#x}|IMAGE_DEF at {:#x} (StartUp's at {:#x})|flags "
      "0x{:04x}",
      static_cast<unsigned>(whole.outcome()),
      whole.firstBlock().value_or(0xffff'ffffU),
      def ? def->offset : 0xffff'ffffU,
      own,
      def ? def->imageTypeFlags : 0U);
    judge(whole.outcome() == Pb::Walker::Outcome::closed,
          "the walk over flash finds a closed loop");
    judge(def.has_value() && def->offset == own,
          "its IMAGE_DEF is the one chip/StartUp.hpp writes");
    judge(def.has_value() && def->exe && !def->tbyb && !def->rejected && !def->version.has_value(),
          "an executable, bought, accepted, without a version");
    judge(Pb::partitionTable(flash()).has_value() == romHasTable,
          "a partition table read from flash exactly when the boot ROM has one");

    std::uint32_t reads{};
    auto const    pieces = walkInReads(reads);
    UC_LOG_I("BOOTLOCKS|WALKER|{} reads of at most {} bytes", reads, Pb::maxReadBytes);
    judge(pieces.outcome() == whole.outcome() && pieces.imageDef() == def,
          "Walker fed one read at a time ends where the walk over memory does");

    // the boot ROM's rules on this chip, and its whole flash boot predicted with them
    auto const rules = Pb::bootRulesOfThisChip();
    UC_LOG_I("BOOTLOCKS|RULES|boot ROM A{}|slot size {}|secure {}",
             static_cast<unsigned>(rules.rom),
             rules.slotSize,
             rules.secure);
    judge(static_cast<unsigned>(rules.rom) == Kvasir::Memory::load<std::uint8_t>(0x13U),
          "Picobin::romVersion is the boot ROM's version byte");
    auto const prediction = Pb::predictBoot(flash(), rules);
    judge(romHasTable
            || (prediction.kind == Pb::BootPrediction::Kind::flashImage && prediction.image
                && prediction.image->offset == own),
          "Picobin::predictBoot: this flash image boots, from its own IMAGE_DEF");

    UC_LOG_I("BOOTLOCKS|DONE|ok={}|fail={}", ok, fail);
    // for a variant without log lines: kvasir_bench.py peek ... bootLocksResult
    bootLocksResult.ok   = ok;
    bootLocksResult.fail = fail;
    bootLocksResult.done = resultDone;

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
