// 206_flash_op_record: every flash erase and program records itself in .noInit while it runs and is timed
// (chip_rp_common FlashOps.hpp). Callers mask interrupts around an operation (XIP is off), so one that takes too long
// starves the watchdog's feed, and its reset left no trace before. Now the next boot names the operation it was reset
// in - the boot report's chip line, Kvasir::Flash::opInFlightAtBoot() - and Kvasir::Flash::opTimes() says how long each
// one kept interrupts masked.
//
// A tour across three boots, kept in .noInit:
//   1. erase a sector and program a page: opTimes() (the erase the longest, at its offset); then the watchdog armed to
//      bite in the middle of a 15-page program, interrupts masked as every caller does.
//   2. after the bite: the boot report's line, opInFlightAtBoot() = that program (offset, size), the same at a second
//      call, the reset cause the watchdog; an erase that ends; then a clean reset outside any operation.
//   3. opInFlightAtBoot() none: the run before ended every operation it began.
//
// For an image the boot ROM loads itself: a decryption stage (picotool's, for an encrypted image) loads over all of
// SRAM at every boot, .noInit included, and the record never reaches the next boot there.
//
// Judges itself: FLASHOP|DONE|ok=..|fail=..
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/FlashOps.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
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
using Op           = Kvasir::Flash::OpInFlight;
using WatchdogCtrl = Kvasir::Peripheral::WATCHDOG::Registers<>::CTRL;
using WatchdogLoad = Kvasir::Peripheral::WATCHDOG::Registers<>::LOAD;

// the seventh sector from the flash's end (15, 107: the last two and the fifth; i2c_testing the fourth and third; 204
// the sixth)
constexpr std::uint32_t sector    = HW::Board::flashBytes - 7 * Kvasir::Flash::sectorSize;
constexpr std::uint32_t pageBytes = Kvasir::Flash::pageSize;
// the program the watchdog bites in: the sector's other 15 pages, one ROM call
constexpr std::uint32_t bittenOffset = sector + pageBytes;
constexpr std::uint32_t bittenBytes  = Kvasir::Flash::sectorSize - pageBytes;

struct Tour {
    static constexpr std::uint32_t magicValue = 0x464F'5054U;   // "TPOF"
    std::uint32_t                  magic;
    std::uint32_t                  step;
    std::uint32_t                  ok;
    std::uint32_t                  fail;
};

// volatile: uninitialised, and read back after the resets
[[gnu::section(".noInit")]] Tour volatile tour;

std::array<std::uint8_t, Kvasir::Flash::sectorSize> data{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("FLASHOP|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

void logTimes(std::string_view after) {
    auto const t = Kvasir::Flash::opTimes();
    UC_LOG_I("FLASHOP|TIMES|after {}|last {}|longest {} ({} at {:#010x})",
             after,
             t.last,
             t.longest,
             Kvasir::Flash::name(t.longestKind),
             t.longestOffset);
}

// the printer reads the whole image right after a reset or flash: no flash write until it is done (kvasir-chip-rp
// flash-xip.md: a write into that read left the QMI stuck)
void waitForPrinterRead() {
    static_cast<void>(Kvasir::AnnouncedReset::waitForPrinter(3'000'000));
    auto const until = Clock::now() + 500ms;
    while(Clock::now() < until) {}
}

void erase(std::uint32_t offset) {
    Kvasir::Core::IrqGuard const guard{};
    Kvasir::Bootrom::flashErase(offset, 1);
}

void program(std::uint32_t offset,
             std::uint32_t bytes) {
    Kvasir::Core::IrqGuard const guard{};
    Kvasir::Bootrom::flashWrite(offset, data.data(), bytes);
}

bool sameOp(std::optional<Op> const& a,
            std::optional<Op> const& b) {
    if(a.has_value() != b.has_value()) { return false; }
    return !a
        || (a->kind == b->kind && a->offset == b->offset && a->bytes == b->bytes
            && a->startUs == b->startUs);
}

[[noreturn]] void stepErasePrograms() {
    waitForPrinterRead();
    auto const atBoot = Kvasir::Flash::opInFlightAtBoot();
    UC_LOG_I("FLASHOP|START|a reset in a flash operation before this boot: {}",
             std::string_view{atBoot ? "yes" : "none"});
    for(std::size_t i = 0; i != data.size(); ++i) {
        data[i] = static_cast<std::uint8_t>(i * 7U + 1U);
    }

    erase(sector);
    logTimes("the erase");
    auto const afterErase = Kvasir::Flash::opTimes();
    judge(afterErase.last > 0us && afterErase.longest == afterErase.last
            && afterErase.longestKind == Op::Kind::erase && afterErase.longestOffset == sector,
          "the erase timed: the longest so far, at its offset");
    program(sector, pageBytes);
    logTimes("one page");
    auto const afterPage = Kvasir::Flash::opTimes();
    judge(afterPage.last > 0us && afterPage.last < afterPage.longest
            && afterPage.longestKind == Op::Kind::erase,
          "the page program timed, shorter than the erase");
    judge(sameOp(Kvasir::Flash::opInFlightAtBoot(), atBoot),
          "opInFlightAtBoot() the same after this boot's operations");

    // the watchdog bites a third into the 15-page program (each page took afterPage.last): interrupts masked, nothing
    // feeds it. The RP2040 counts the watchdog down twice a tick (RP2040-E1, WatchdogMath.hpp).
    constexpr std::uint32_t perTick = Kvasir::Chip::part == Kvasir::Chip::Part::rp2040 ? 2U : 1U;
    auto const              pageUs  = static_cast<std::uint32_t>(afterPage.last.count());
    std::uint32_t const     biteUs  = pageUs * (bittenBytes / pageBytes) / 3U;
    UC_LOG_I("FLASHOP|ARM|a {} B program at {:#010x}, the watchdog in {} us",
             bittenBytes,
             bittenOffset,
             biteUs);
    tour.step = 1;
    waitForPrinterRead();
    static_cast<void>(Kvasir::AnnouncedReset::announce(2'000));
    {
        Kvasir::Core::IrqGuard const guard{};
        apply(write(WatchdogLoad::load, biteUs * perTick));
        apply(set(WatchdogCtrl::enable),
              clear(WatchdogCtrl::pause_dbg0),
              clear(WatchdogCtrl::pause_dbg1),
              clear(WatchdogCtrl::pause_jtag));
        Kvasir::Bootrom::flashWrite(bittenOffset, data.data() + pageBytes, bittenBytes);
    }
    // the bite came after the program: the next boot finds no operation in flight and says so
    UC_LOG_W("FLASHOP|ARM|the program ended before the watchdog bit");
    while(true) {}
}

[[noreturn]] void stepAfterTheBite() {
    auto const op = Kvasir::Flash::opInFlightAtBoot();
    if(op) {
        UC_LOG_I("FLASHOP|IN_FLIGHT|{} of {} B at {:#010x}, begun {} us into its boot",
                 Kvasir::Flash::name(op->kind),
                 op->bytes,
                 op->offset,
                 op->startUs);
    }
    judge(Kvasir::PM::resetCause() == Kvasir::PM::ResetCause::watchdogTimer,
          "this boot came from the watchdog");
    judge(op && op->kind == Op::Kind::program && op->offset == bittenOffset
            && op->bytes == bittenBytes && op->startUs != 0,
          "opInFlightAtBoot(): the program the watchdog bit in");
    judge(sameOp(Kvasir::Flash::opInFlightAtBoot(), op), "the same at a second call");

    waitForPrinterRead();
    erase(sector);
    logTimes("an erase that ends");
    judge(Kvasir::Flash::opTimes().last > 0us, "this boot's erase timed");
    judge(sameOp(Kvasir::Flash::opInFlightAtBoot(), op),
          "and the previous run's record still the boot's answer");

    tour.step = 2;
    waitForPrinterRead();
    static_cast<void>(Kvasir::AnnouncedReset::announce(2'000));
    Kvasir::Chip::reboot();
}

void stepClean() {
    judge(!Kvasir::Flash::opInFlightAtBoot(), "after a clean reset: no operation in flight");
    UC_LOG_I("FLASHOP|DONE|ok={}|fail={}", tour.ok, tour.fail);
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
        stepErasePrograms();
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
