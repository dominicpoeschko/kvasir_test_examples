// 107_flash_cells: settings in flash that survive a power cut at any moment (Kvasir::Flash::CellStore,
// kvasir/Runtime/CellStore.hpp). A boot counter and a blink period live in a ring of 256-byte cells over the flash's last
// two sectors: every boot appends one cell; a sector is erased only when the ring comes back to it, never the one
// holding the newest value. 15_flash_eeprom stores the same Settings in the same region: this continues its count. A tour of 33 reboots checks the
// ring on the board; its last boot shows CellEeprom's retry. Judges itself: CELLS|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Flash::CellStore<Region, Settings> over chip/rp_common FlashRegion.hpp's Region (its
//     outsideImage(): a region over the firmware is refused, nothing written)
//   - load(T&) (mounts: every cell header read, the newest valid by sequence), store(v) -> Written (sequence,
//     block, cell, erased) or a CellError; stats() (scanned, invalid, torn)
//   - the wear: one 256-byte page program per boot, a sector erase every 16th (the erase boot's write time)
//   - Kvasir::Flash::CellEeprom<Store, Clock> (the RAM copy, listed in the Startup list): a save the flash refuses
//     stays pending, and its Hook::MainLoop entry stores it again after 1 s, then 2 s - in by itself once the flash
//     takes it (a region that refuses two programs stands in for a flash locked or busy for a while)
#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/FlashRegion.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/CellStore.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// 15_flash_eeprom's Settings, the same layout
struct Settings {
    using Period = std::chrono::duration<std::uint32_t, std::milli>;

    std::uint32_t bootCount{0};
    Period        blinkPeriod{500ms};

    bool operator==(Settings const&) const = default;
};

constexpr Settings::Period periodFor(std::uint32_t bootCount) {
    return Settings::Period{100ms} * (1 + bootCount % 8);
}

constexpr std::uint32_t flashEnd = HW::Board::flashBytes;
using FlashRegion = Kvasir::Flash::Region<flashEnd - 2 * Kvasir::Flash::sectorSize, 2>;

// The flash region with one lever more: it refuses the next `refuse` programs (nothing written), as a flash that is
// locked or busy for a while would - what CellEeprom's retry is for. 0 the whole tour.
struct Region : FlashRegion {
    static inline std::uint32_t refuse{};

    static bool program(std::uint32_t              addr,
                        std::span<std::byte const> in) {
        if(refuse != 0) {
            --refuse;
            return false;
        }
        return FlashRegion::program(addr, in);
    }
};

using Store = Kvasir::Flash::CellStore<Region, Settings>;
static_assert(Store::cellBytes == 256 && Store::cellsPerBlock == 16 && Store::blocks == 2,
              "16 cells of 256 bytes in each of two sectors");

// The RAM copy over the same store: value() loads the newest cell once, writeValue() stores the copy; a refused
// store stays pending and turn() (its Hook::MainLoop entry) tries again after a pause doubling from 1 s.
using Saved = Kvasir::Flash::CellEeprom<Store, Clock>;

// the RP2350's bootrom reboot leaves the watchdog running (97's note): disarmed first thing
struct WatchdogConfig {
    static constexpr auto clockSpeed   = HW::crystalSpeed;
    static constexpr auto overrunTime  = std::chrono::milliseconds{500};
    static constexpr bool pauseOnDebug = false;
};

using Watchdog = Kvasir::Watchdog<WatchdogConfig>;

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::Watchdog;
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Saved>;

namespace {
constexpr std::uint32_t tourBoots
  = 33;   // two sectors of 16 cells and one more: the ring comes back once

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xCE11'70E5U;
    static constexpr std::uint32_t expectValue = 0xCE11'B007U;
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  boots;
    std::uint32_t                  lastSequence;
    std::uint32_t                  lastCount;
    std::uint32_t                  erases;
    std::uint32_t                  ok;
    std::uint32_t                  fail;
};

[[gnu::section(".noInit")]] Tour volatile tour;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("CELLS|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// CellEeprom's retry: the flash refuses the next two programs, writeValue() says no and keeps the save pending, the
// main loop's Hook::MainLoop entries (Saved::turn()) store it again at 1 s (refused) and 3 s (in).
void retryTour(Settings const& stored) {
    auto& v = Saved::value();
    judge(v == stored, "CellEeprom: value() is the newest cell, this boot's");
    v.blinkPeriod   = periodFor(v.bootCount + 1);   // a change: the save writes a cell
    Region::refuse  = 2;
    auto const t0   = Clock::now();
    bool const went = Saved::writeValue();
    UC_LOG_I("CELLS|RETRY|first save|{}|pending={}|failures={}",
             std::string_view{went ? "stored" : "refused"},
             Saved::pending(),
             Saved::retry().failures);
    while(Saved::pending() && Clock::now() - t0 < 10s) { Startup::run<Kvasir::Hook::MainLoop>(); }
    auto const took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0);
    Store::forget();   // mount again: the cell is read back from the flash
    Settings   back{};
    bool const loaded = Store::load(back);
    UC_LOG_I("CELLS|RETRY|in after {}|pending={}|refusals left={}|reloaded {}",
             took,
             Saved::pending(),
             Region::refuse,
             std::string_view{loaded && back == v ? "the saved value" : "something else"});
    judge(!went && !Saved::pending() && Region::refuse == 0 && took >= 3s && took < 4s && loaded
            && back == v,
          "CellEeprom: two refused stores, then in by its MainLoop entry at 1 s + 2 s");
}
}   // namespace

int main() {
    Watchdog::disarm();
    HW::logBoardBanner();
    auto const cause    = Kvasir::PM::resetCause();
    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    // A listening printer arms the announced-reset block first and then reads the whole image for its firmware check:
    // a flash erase or program meanwhile (XIP off) can leave the QMI stuck in direct mode.
    // So after it arms, give it its check before this boot writes.
    if(Kvasir::AnnouncedReset::waitForPrinter(3'000'000)) {
        auto const until = Clock::now() + 500ms;
        while(Clock::now() < until) {}
    }
    if(!tourBoot) {
        tour.magic        = Tour::magicValue;
        tour.boots        = 0;
        tour.lastSequence = 0;
        tour.erases       = 0;
        tour.ok           = 0;
        tour.fail         = 0;
        UC_LOG_I("107_flash_cells: store at {:#010x}, {} x {} B, {} cells of {} B, Settings {} B",
                 Kvasir::Flash::xipBase + Region::start,
                 Store::blocks,
                 Store::sectorBytes,
                 Store::totalCells,
                 Store::cellBytes,
                 sizeof(Settings));
    }

    Settings   s{};
    auto const t0     = Clock::now();
    bool const loaded = Store::load(s);
    auto const mount  = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
    auto const st     = Store::stats();
    UC_LOG_I("CELLS|MOUNT|sequence={}|block={}|cell={}|scanned={}|invalid={}|torn={}|{}|{}",
             st.sequence,
             st.block,
             st.cell,
             st.scanned,
             st.invalid,
             st.torn,
             mount,
             std::string_view{loaded ? "loaded" : "empty"});

    ++s.bootCount;
    s.blinkPeriod    = periodFor(s.bootCount);
    auto const t1    = Clock::now();
    auto const w     = Store::store(s);
    auto const write = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t1);
    if(!w) {
        UC_LOG_E("CELLS|STORE|failed|{}", static_cast<unsigned>(w.error()));
        judge(false, "store");
    } else {
        UC_LOG_I("CELLS|STORE|boot count {}|sequence={}|block={}|cell={}|{}|{}",
                 s.bootCount,
                 w->sequence,
                 w->block,
                 w->cell,
                 write,
                 std::string_view{w->erased ? "erased a sector first" : "no erase"});
        if(tourBoot) {
            judge(st.sequence == tour.lastSequence && w->sequence == tour.lastSequence + 1
                    && s.bootCount == tour.lastCount + 1,
                  "the newest cell is the last boot's, the new one the next sequence");
            judge(!w->erased || w->cell == 0, "an erase only at a sector's first cell");
        }
        if(w->erased) { tour.erases = tour.erases + 1; }
        tour.lastSequence = w->sequence;
        tour.lastCount    = s.bootCount;
    }

    tour.boots = tour.boots + 1;
    if(tour.boots < tourBoots) {
        tour.expect = Tour::expectValue;
        Kvasir::Bootrom::reboot();   // announces itself to the printer
    }
    judge(tour.erases >= 1, "the ring came back to a sector and erased it");
    retryTour(s);
    UC_LOG_I("CELLS|DONE|boots={}|erases={}|ok={}|fail={}",
             tour.boots,
             tour.erases,
             tour.ok,
             tour.fail);

    HW::Every<Clock> blink{s.blinkPeriod};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();   // StackProtector, the CellEeprom's retry
    }
}

template struct Kvasir::Startup::Start<Startup>;
