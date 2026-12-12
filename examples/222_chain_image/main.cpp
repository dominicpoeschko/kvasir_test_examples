// 222_chain_image: a running image hands the chip to another image through the boot ROM's chain_image - the last act
// of a firmware that starts its loader, or a loader that starts the firmware it checked. Here the image chains itself:
// the window is the flash from byte 0, where the boot ROM finds this very image again.
//
// A tour across three runs, kept in .noInit:
//   1. Picobin::walk over the flash: Walker::loadTargets() is none (no LOAD_MAP: the image runs in place, chain_image
//      copies nothing over RAM) - what a caller checks before it hands a window to the ROM, so the copy cannot reach
//      what still has to run. Then Bootrom::chainImageOrReboot(): interrupts and the other core stopped, DMA and PIO
//      reset, the MPU off, the SHA-256 block and the boot locks claimed, the ROM called from a RAM function with a work
//      area in SRAM
//   2. the chained run: BOOT_INFO's boot type has the CHAINED flag (0x80), no reset came between (the run counter in
//      .noInit counts on); then a normal reboot
//   3. after the reboot: the boot type is the plain one again
//
// Judges itself: CHAIN|DONE|ok=..|fail=..
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <bit>
#include <chip/PicobinReader.hpp>
#include <chip/rp_common/BootInfo.hpp>
#include <chip/rp_common/ChainImage.hpp>
#include <chip/rp_common/chip_reset.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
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
namespace Pb = Kvasir::Picobin;
using Info   = Kvasir::Bootrom::BootInfo;

struct Tour {
    static constexpr std::uint32_t magicValue = 0x4E49'4843U;   // "CHIN"
    std::uint32_t                  magic;
    std::uint32_t                  step;
    std::uint32_t                  runs;
    std::uint32_t                  ok;
    std::uint32_t                  fail;
};

// volatile: uninitialised, and read back after the chain and the reboot
[[gnu::section(".noInit")]] Tour volatile tour;

// chain_image's scan work area (RP2350 datasheet 5.4.8.2: word aligned, 3064 bytes needed). In SRAM: the image it
// launches copies nothing (no LOAD_MAP), so nothing overwrites it before the launch
alignas(4) std::array<std::uint8_t,
                      Kvasir::Bootrom::partitionWorkareaBytes> workarea{};
static_assert(Kvasir::Bootrom::partitionWorkareaBytes >= 3064,
              "the work area chain_image needs (5.4.8.2)");

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("CHAIN|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

/// The flash as the boot ROM's scan sees it: from byte 0, untranslated.
std::span<std::byte const> flash() {
    return {std::bit_cast<std::byte const*>(std::uintptr_t{Kvasir::Flash::xipUntranslatedBase}),
            HW::Board::flashBytes};
}

void logBootType(std::string_view when,
                 Info const&      info) {
    UC_LOG_I("CHAIN|BOOT_INFO|{}|run {}|boot type {:#04x}|chained {}",
             when,
             tour.runs,
             info.bootType,
             (info.bootType & Info::typeChainedFlag) != 0);
}

[[noreturn]] void stepChain() {
    auto const walk = Pb::walk(flash());
    auto const def  = walk.imageDef();
    judge(def.has_value(), "Picobin::walk: the flash holds this image's IMAGE_DEF");
    judge(!walk.loadTargets().has_value(),
          "Walker::loadTargets(): none - no LOAD_MAP, the chain copies nothing over RAM");
    auto const info = Kvasir::Bootrom::bootInfo();
    logBootType("before the chain", info);
    judge(info.valid && (info.bootType & Info::typeChainedFlag) == 0, "this run was not chained");

    tour.step = 1;
    UC_LOG_I("CHAIN|GO|window {:#010x} + {:#x}|work area {} B",
             Kvasir::Flash::xipBase,
             HW::Board::flashBytes,
             workarea.size());
    static_cast<void>(Kvasir::AnnouncedReset::waitForPrinter(3'000'000));
    Kvasir::Bootrom::chainImageOrReboot(Kvasir::Flash::xipBase,
                                        HW::Board::flashBytes,
                                        std::bit_cast<std::uintptr_t>(workarea.data()));
}

[[noreturn]] void stepChained() {
    // no reset came for the printer to see: it finds this run's log once it is listening again (a short run that
    // reboots at once passes unread otherwise)
    static_cast<void>(Kvasir::AnnouncedReset::waitForPrinter(3'000'000));
    auto const until = Clock::now() + 500ms;
    while(Clock::now() < until) {}
    auto const info = Kvasir::Bootrom::bootInfo();
    logBootType("after the chain", info);
    judge(info.valid && (info.bootType & Info::typeChainedFlag) != 0,
          "BOOT_INFO: the boot type carries the CHAINED flag");
    judge(tour.runs == 2, "no reset between: the run counter in .noInit counted on");
    tour.step = 2;
    static_cast<void>(Kvasir::AnnouncedReset::announce(2'000));
    Kvasir::Chip::reboot();
}

void stepRebooted() {
    auto const info = Kvasir::Bootrom::bootInfo();
    logBootType("after a normal reboot", info);
    judge(info.valid && (info.bootType & Info::typeChainedFlag) == 0,
          "the CHAINED flag gone again");
    UC_LOG_I("CHAIN|DONE|ok={}|fail={}", tour.ok, tour.fail);
    tour.magic = 0;   // the next flash starts the tour again
}
}   // namespace

int main() {
    HW::logBoardBanner();
    if(tour.magic != Tour::magicValue) {
        tour.magic = Tour::magicValue;
        tour.step  = 0;
        tour.runs  = 0;
        tour.ok    = 0;
        tour.fail  = 0;
    }
    tour.runs = tour.runs + 1;
    if(tour.step == 0) { stepChain(); }
    if(tour.step == 1) { stepChained(); }
    stepRebooted();

    HW::Every<Clock> blink{500ms, Clock::now() + 500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
