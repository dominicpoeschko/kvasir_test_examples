// 211_flash_busy_boot: a reset in the middle of a sector erase boots the image again, not BOOTSEL (chip_rp_common
// FlashBusyBoot.hpp); the watchdog survives the boot ROM's explicit_buy (BootInfo.hpp); the block reader's footprint and
// signer key of the image itself (chip/PicobinReader.hpp). RP2350_ONLY. Judges itself: BUSYBOOT|DONE|ok=..|fail=..
//
// The boot ROM reads the flash once per boot and never asks whether it is ready. A sector erase goes on inside the
// flash after the chip that started it was reset, and a busy flash answers no read: the ROM finds no image and stays in
// BOOTSEL. Every flash erase, program and buy now arms the watchdog boot vector while it runs; after a watchdog or
// core reset its routine waits for the flash and resets the chip once more, carrying the first reset's REASON.
//
// A tour across three boots, kept in .noInit:
//   0. the walk over the image's own flash: footprint() is its IMAGE_DEF block alone (no load map: it runs in place),
//      no signer key (not signed); explicitBuy() with the watchdog on leaves it on (the ROM's buy clears CTRL.ENABLE
//      first thing); a written sector's erase timed, the sector written again, and the watchdog armed to bite a third
//      into its erase, interrupts masked as every caller does.
//   1. after the bite - booted at all, which is the point: Flash::BusyBoot::atBoot() says the flash was busy (more than
//      the two ready reads), then ready, and that the routine's reset found POWMAN on the LPOSC; the reset cause is the watchdog's timeout, not the routine's forced reset
//      (PM::resetCause, resetKind, resetSources' reasonCarried); opInFlightAtBoot() the erase. Then a clean reboot.
//   2. after the clean reboot: no busy flash, nothing carried.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/PicobinReader.hpp>
#include <chip/rp_common/BootInfo.hpp>
#include <chip/rp_common/FlashOps.hpp>
#include <chip/rp_common/chip_reset.hpp>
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
namespace Pb       = Kvasir::Picobin;
using Op           = Kvasir::Flash::OpInFlight;
using WatchdogCtrl = Kvasir::Peripheral::WATCHDOG::Registers<>::CTRL;
using WatchdogLoad = Kvasir::Peripheral::WATCHDOG::Registers<>::LOAD;

// the eighth sector from the flash's end (15, 107: the last two; the fifth; i2c_testing the fourth and third; 204 the
// sixth; 206 the seventh)
constexpr std::uint32_t sector = HW::Board::flashBytes - 8 * Kvasir::Flash::sectorSize;

struct Tour {
    static constexpr std::uint32_t magicValue = 0x5942'5442U;   // "BTBY"
    std::uint32_t                  magic;
    std::uint32_t                  step;
    std::uint32_t                  ok;
    std::uint32_t                  fail;
};

// volatile: uninitialised, and read back after the resets
[[gnu::section(".noInit")]] Tour volatile tour;

std::array<std::uint8_t, Kvasir::Flash::sectorSize>                     data{};
std::array<std::uint32_t, Kvasir::Bootrom::explicitBuyScratchBytes / 4> buyScratch{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("BUSYBOOT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// the printer reads the whole image right after a reset or flash: no flash write until it is done (kvasir-chip-rp
// flash-xip.md: a write into that read left the QMI stuck)
void waitForPrinterRead() {
    static_cast<void>(Kvasir::AnnouncedReset::waitForPrinter(3'000'000));
    auto const until = Clock::now() + 500ms;
    while(Clock::now() < until) {}
}

void erase() {
    Kvasir::Core::IrqGuard const guard{};
    Kvasir::Bootrom::flashErase(sector, 1);
}

void writeSector() {
    Kvasir::Core::IrqGuard const guard{};
    Kvasir::Bootrom::flashWrite(sector, data.data(), data.size());
}

bool watchdogOn() { return get<0>(apply(read(WatchdogCtrl::enable))) != 0U; }

/// The flash as the boot ROM's flash scan sees it: from byte 0, untranslated.
std::span<std::byte const> flash() {
    return {reinterpret_cast<std::byte const*>(Kvasir::Flash::xipUntranslatedBase),
            HW::Board::flashBytes};
}

void imageFootprint() {
    auto const walk = Pb::walk(flash());
    auto const def  = walk.imageDef();
    auto const fp   = walk.footprint();
    auto const own
      = reinterpret_cast<std::uintptr_t>(Kvasir::Startup::imageDef.data()) - Kvasir::Flash::xipBase;
    UC_LOG_I(
      "BUSYBOOT|FOOTPRINT|IMAGE_DEF at {:#x}|footprint [{:#x}, {:#x})|load map {}|signer key {}",
      def ? def->offset : 0xffff'ffffU,
      fp ? fp->first : 0U,
      fp ? fp->end : 0U,
      fp && fp->loadMap,
      std::string_view{def && def->signerKeyHash ? "yes" : "none"});
    judge(
      fp.has_value() && !fp->loadMap && fp->first == own
        && fp->end - fp->first == Kvasir::Startup::imageDef.size() * 4U,
      "Walker::footprint(): this image's IMAGE_DEF block alone, no load map (it runs in place)");
    judge(def.has_value() && !def->signature && !def->signerKeyHash.has_value(),
          "ParsedBlock::signerKeyHash: none, the image is not signed");
}

void buyKeepsTheWatchdog() {
    // armed for 8 s: far past this step, never fed; switched off again below
    apply(write(WatchdogLoad::load, 8'000'000U));
    apply(set(WatchdogCtrl::enable),
          clear(WatchdogCtrl::pause_dbg0),
          clear(WatchdogCtrl::pause_dbg1),
          clear(WatchdogCtrl::pause_jtag));
    bool const before = watchdogOn();
    int        buy{};
    {
        Kvasir::Core::IrqGuard const guard{};
        buy = Kvasir::Bootrom::explicitBuy(buyScratch);
    }
    bool const after = watchdogOn();
    apply(clear(WatchdogCtrl::enable));
    UC_LOG_I("BUSYBOOT|BUY|explicit_buy {}|watchdog on before {}|after {}", buy, before, after);
    judge(
      buy == 0 && before && after,
      "Bootrom::explicitBuy on an image that is no trial: 0, and the watchdog still on after it");
}

[[noreturn]] void stepEraseBitten() {
    waitForPrinterRead();
    imageFootprint();
    buyKeepsTheWatchdog();

    for(std::size_t i = 0; i != data.size(); ++i) {
        data[i] = static_cast<std::uint8_t>(i * 5U + 3U);
    }
    // a written sector's erase: a blank one is over in about a millisecond
    erase();
    writeSector();
    erase();
    auto const eraseUs = static_cast<std::uint32_t>(Kvasir::Flash::opTimes().last.count());
    writeSector();
    std::uint32_t const biteUs = eraseUs / 3U;
    UC_LOG_I(
      "BUSYBOOT|ARM|a written sector's erase took {} us: the watchdog bites {} us into the next",
      eraseUs,
      biteUs);
    judge(eraseUs > 3 * 1000U,
          "the written sector's erase takes milliseconds: a bite a third in finds it busy");

    tour.step = 1;
    waitForPrinterRead();
    static_cast<void>(Kvasir::AnnouncedReset::announce(2'000));
    {
        Kvasir::Core::IrqGuard const guard{};
        apply(write(WatchdogLoad::load, biteUs));   // the RP2350's watchdog counts once a 1 us tick
        apply(set(WatchdogCtrl::enable),
              clear(WatchdogCtrl::pause_dbg0),
              clear(WatchdogCtrl::pause_dbg1),
              clear(WatchdogCtrl::pause_jtag));
        Kvasir::Bootrom::flashErase(sector, 1);
    }
    // the bite came after the erase: the next boot finds no busy flash and says so
    UC_LOG_W("BUSYBOOT|ARM|the erase ended before the watchdog bit");
    while(true) {}
}

[[noreturn]] void stepAfterTheBite() {
    auto const busy = Kvasir::Flash::BusyBoot::atBoot();
    if(busy) {
        UC_LOG_I("BUSYBOOT|AT_BOOT|{} status reads|ready {}|last status {:#04x}|powman on lposc {}",
                 busy->polls,
                 busy->ready,
                 busy->status,
                 busy->powmanOnLposc);
    }
    judge(busy.has_value(),
          "booted after a bite in an erase: the watchdog boot vector's routine ran");
    judge(busy && busy->polls > 2U && busy->ready,
          "it found the flash still erasing, and waited until it read ready twice");
    judge(busy && busy->powmanOnLposc,
          "its reset found POWMAN on the LPOSC: SYSCFG out of reset for the AUXCTRL write");
    judge(Kvasir::PM::resetCause() == Kvasir::PM::ResetCause::watchdogTimer,
          "the reset cause is the watchdog's timeout, not the routine's own forced reset");
    judge(Kvasir::PM::resetKind() == Kvasir::ResetKind::watchdogTimeout,
          "and so the boot guard's reset kind (a hang counts)");
    auto const sources = Kvasir::PM::resetSources();
    UC_LOG_I("BUSYBOOT|SOURCES|{}", sources);
    judge((sources & Kvasir::PM::ResetSource::reasonCarried) != Kvasir::PM::ResetSource::none
            && (sources & Kvasir::PM::ResetSource::wdTimer) != Kvasir::PM::ResetSource::none
            && (sources & Kvasir::PM::ResetSource::wdForce) == Kvasir::PM::ResetSource::none,
          "resetSources(): REASON carried across, TIMER and not the routine's FORCE");
    auto const op = Kvasir::Flash::opInFlightAtBoot();
    judge(op && op->kind == Op::Kind::erase && op->offset == sector,
          "opInFlightAtBoot(): the erase the watchdog bit in");

    waitForPrinterRead();
    erase();   // the interrupted erase left the sector half done: a whole one
    tour.step = 2;
    waitForPrinterRead();
    static_cast<void>(Kvasir::AnnouncedReset::announce(2'000));
    Kvasir::Chip::reboot();
}

void stepClean() {
    judge(!Kvasir::Flash::BusyBoot::atBoot(), "after a clean reboot: no busy flash at boot");
    judge((Kvasir::PM::resetSources() & Kvasir::PM::ResetSource::reasonCarried)
            == Kvasir::PM::ResetSource::none,
          "and no REASON carried");
    UC_LOG_I("BUSYBOOT|DONE|ok={}|fail={}", tour.ok, tour.fail);
    tour.magic = 0;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    bool const touring = tour.magic == Tour::magicValue && (tour.step == 1 || tour.step == 2);
    if(!touring) {
        tour.magic = Tour::magicValue;
        tour.step  = 0;
        tour.ok    = 0;
        tour.fail  = 0;
        stepEraseBitten();
    }
    if(tour.step == 1) { stepAfterTheBite(); }
    stepClean();

    HW::Every<Clock> blink{500ms, Clock::now() + 500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
