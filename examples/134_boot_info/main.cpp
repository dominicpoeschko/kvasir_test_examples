// 134_boot_info: what the boot ROM says about this boot, and flash data read the way an image launched from an A/B
// partition must read it. Judges itself: BOOTINFO|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Flash::XipUntranslatedBase / untranslated(): a flash byte read past the QMI's address translation
//     (RP2350 0x1c000000; the RP2040 has no translation, its uncached 0x13000000). FlashRegion::read goes
//     there, so a store in a data partition stays readable from a partitioned image.
//     On a board without a partition table (this one) translation is the identity: both windows give the same bytes.
//   - Region::outsideImage() in flash bytes: a region over the image is refused, one past it accepted (on the RP2350
//     through flash_runtime_to_storage_addr, so it holds in a partitioned image too)
//   - _LINKER_image_end_flash_, the end of the flash image outsideImage() compares with: in this single-core image
//     nothing is loaded after .data, so it is .data's load end
//   - RP2350: Kvasir::Bootrom::bootInfo() (get_sys_info BOOT_INFO: TBYB/update flags, partition, boot type,
//     diagnostic) and trialBoot(), the check FirstInitStep uses to leave the boot ROM's watchdog of a TBYB trial
//     running; Kvasir::Bootrom::explicitBuy() on an image that is no trial: 0, and the flash is not touched
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/FlashRegion.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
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
constexpr std::uint32_t flashEnd = HW::Board::flashBytes;
using LastSector                 = Kvasir::Flash::Region<flashEnd - Kvasir::Flash::sectorSize, 1>;
using FirstSector                = Kvasir::Flash::Region<0, 1>;   // the image starts here

std::uint32_t ok{};
std::uint32_t fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("BOOTINFO|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// the same bytes through the translated window and through the untranslated one
bool sameThroughBoth(std::uint32_t flashOffset) {
    std::array<std::byte, 256> viaXip{};
    std::array<std::byte, 256> viaUntranslated{};
    std::memcpy(viaXip.data(),
                reinterpret_cast<std::byte const*>(Kvasir::Flash::xipBase + flashOffset),
                viaXip.size());
    std::memcpy(viaUntranslated.data(),
                reinterpret_cast<std::byte const*>(
                  Kvasir::Flash::untranslated(Kvasir::Flash::xipBase + flashOffset)),
                viaUntranslated.size());
    return viaXip == viaUntranslated;
}

[[maybe_unused]] std::uint32_t sum(std::uint32_t flashOffset,
                                   std::size_t   bytes) {
    std::uint32_t s{};
    for(std::size_t i = 0; i != bytes; i += 4) {
        s = s * 31U
          + Kvasir::Memory::load<std::uint32_t>(
              Kvasir::Flash::untranslated(Kvasir::Flash::xipBase + flashOffset + i));
    }
    return s;
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    UC_LOG_I("BOOTINFO|untranslated window {:#010x}", Kvasir::Flash::xipUntranslatedBase);
    judge(sameThroughBoth(0), "the image's first bytes: the same through both windows");
    judge(sameThroughBoth(flashEnd - Kvasir::Flash::sectorSize),
          "the last sector: the same through both windows");

    std::array<std::byte, 16> viaRegion{};
    judge(LastSector::read(0, viaRegion)
            && std::memcmp(
                 viaRegion.data(),
                 reinterpret_cast<std::byte const*>(Kvasir::Flash::xipBase + LastSector::start),
                 viaRegion.size())
                 == 0,
          "Region::read gives the last sector's bytes");
    judge(!FirstSector::outsideImage(), "a region over the image is refused");
    judge(LastSector::outsideImage(), "a region past the image is accepted");
    auto const imageEnd = Kvasir::Startup::linkerAddress<_LINKER_image_end_flash_>();
    UC_LOG_I("BOOTINFO|image end {:#010x}", imageEnd);
    judge(imageEnd == Kvasir::Startup::linkerAddress<_LINKER_data_end_flash_>(),
          "the image ends at .data's load end (nothing loaded after it)");

#ifdef KVASIR_CHIP_RP2350
    auto const info = Kvasir::Bootrom::bootInfo();
    UC_LOG_I(
      "BOOTINFO|valid={}|tbyb_and_update={:#04x}|partition={}|boot_type={:#04x}|diagnostic={:#"
      "010x}",
      info.valid,
      info.tbybAndUpdate,
      info.partition,
      info.bootType,
      info.diagnostic);
    judge(info.valid, "the boot ROM answered BOOT_INFO");
    // the boot ROM's translation answers in the XIP space: identity without a partition table
    auto const storage
      = Kvasir::Bootrom::flashRuntimeToStorageAddr(Kvasir::Flash::xipBase + 0x1000U);
    UC_LOG_I("BOOTINFO|runtime {:#010x} is storage {:#010x}",
             Kvasir::Flash::xipBase + 0x1000U,
             storage);
    judge(storage == static_cast<int>(Kvasir::Flash::xipBase + 0x1000U),
          "flash_runtime_to_storage_addr: the XIP address itself without a partition table");
    judge(!info.trialBoot(), "a debugger-flashed image is no TBYB trial");

    // A printer reads the whole image right after it arms; a flash operation then can wedge the QMI (107's note).
    // explicit_buy should not touch flash on an image that is no trial, but it may.
    if(Kvasir::AnnouncedReset::waitForPrinter(3'000'000)) {
        auto const until = Clock::now() + 500ms;
        while(Clock::now() < until) {}
    }
    static std::array<std::uint32_t, Kvasir::Bootrom::explicitBuyScratchBytes / 4> scratch{};
    auto const before = sum(0, Kvasir::Flash::sectorSize);
    int        rc{};
    {
        Kvasir::Core::IrqGuard const guard{};
        rc = Kvasir::Bootrom::explicitBuy(scratch);
    }
    UC_LOG_I("BOOTINFO|explicit_buy={}", rc);
    judge(rc == 0, "explicit_buy on an image that is no trial returns 0");
    judge(sum(0, Kvasir::Flash::sectorSize) == before,
          "and leaves the image's first sector as it was");
#endif

    UC_LOG_I("BOOTINFO|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
