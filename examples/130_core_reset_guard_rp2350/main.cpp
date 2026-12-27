// 130_core_reset_guard_rp2350: RP2350 only. A reset of core 0 alone (AIRCR.SYSRESETREQ) while core 1 reads flash -
// core 1 and DMA stopped before the boot ROM touches the QMI by Kvasir::CoreResetGuard (chip_rp2350
// chip/CoreResetGuard.hpp), and what core 1 read from flash in that window, shown either way.
//
// What it shows
//   - Kvasir::CoreResetGuard, armed by Core1 (SecondaryCore) with no line of its own: it arms the boot ROM's watchdog
//     boot vector (RP2350 datasheet 5.2.4) with a RAM routine that, on every non-POR/BOR reset, aborts DMA and puts core 1 back into the ROM's holding pen
//     and returns to the ROM - before "Prepare for Image Boot" sets the QMI up for the flash boot
//   - core 1 (a RAM loop, so its own fetches do not touch the flash) reading a 64 KiB table in flash all the time,
//     through the cached view and the uncached one (XIP_NOCACHE_NOALLOC) in turn, and comparing every word with the
//     value it computes: the first wrong word of a boot (address, what came back, the TIMER0 count) lands in .noInit,
//     and the next boot logs it. Without the guard (`xgRequest 2`, or SCRATCH4 cleared by the host) that is what core
//     1 saw while the boot ROM worked; with it, nothing
//
// Requests, by the host: `kvasir_bench.py poke <tree> 130_core_reset_guard_rp2350_<variant> xgRequest <n>`
//   1 SYSRESETREQ from core 0, core 1 reading, the guard armed
//   2 the same with the guard disarmed first (WATCHDOG SCRATCH4 = 0): the A/B baseline
// A debugger can write AIRCR itself (and clear SCRATCH4 for the baseline): the host script that runs the A/B does so.
// Host scripts read `xgBoots`, `xgArmedAtReset` and `xgLast` (the boot before's record) over SWD.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/CoreResetGuard.hpp>
#include <chrono>
#include <core/Barrier.hpp>
#include <cstdint>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <uc_log/Runtime.hpp>

using namespace std::chrono_literals;

// TIMER: one counter for the chip, readable from both cores (HWConfigCommon.hpp)
using Clock = HW::TimerClock;

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

[[noreturn]] void core1Main();

using Core1 = Kvasir::Startup::
  SecondaryCore<&core1Main, Kvasir::Startup::LaunchTimeout<Clock, 2000>, Core1FaultHandler>;

// Before Core1 in the list: the boot before's record is taken while core 1 is parked (the guard or FirstInitStep
// parked it; Core1's runtimeInit starts it again, and it writes xgJunk at once)
struct TakeRecord {
    static void runtimeInit();
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         TakeRecord,
                                         Core1>;

namespace {
constexpr std::uint32_t xipBase    = 0x1000'0000U;   // RP2350 datasheet 2.2: XIP_BASE
constexpr std::uint32_t xipNoCache = 0x1400'0000U;   // XIP_NOCACHE_NOALLOC_BASE
using TimerRawL = Kvasir::Peripheral::TIMER::Registers<0>::TIMERAWL;   // TIMER0 (12.8)

constexpr std::uint32_t valueAt(std::uint32_t i) { return i * 2654435761U ^ 0x5A5A'5A5AU; }

// 64 KiB: four times the XIP cache (RP2350 datasheet 4.4: 16 kB), so cached reads miss all the time
constexpr std::size_t words = 16384;
constexpr auto        table = [] {
    std::array<std::uint32_t, words> t{};
    for(std::uint32_t i = 0; i < t.size(); ++i) { t[i] = valueAt(i); }
    return t;
}();
}   // namespace

// read by host scripts (gnu::used: nothing in the image reads some of them)
extern "C" {
// what core 1 saw: written by core 1, logged and cleared by the next boot's main
struct XgJunk {
    std::uint32_t count;      // wrong words this boot
    std::uint32_t address;    // the first one's address, as read (cached or uncached view)
    std::uint32_t got;        // what came back
    std::uint32_t expected;   // what it is
    std::uint32_t at;         // TIMER0 when it came back
    std::uint32_t alive;      // TIMER0 at core 1's latest pass over 256 words
    std::uint32_t rounds;     // passes over the table
};

extern XgJunk volatile xgJunk;
extern XgJunk volatile xgLast;
extern std::uint32_t volatile xgRequest;
extern std::uint32_t volatile xgTable;
extern std::uint32_t volatile xgBoots;
extern std::uint32_t volatile xgArmedAtReset;
extern std::uint32_t volatile xgMagic;
[[gnu::used, gnu::section(".noInit.xgJunk")]] XgJunk volatile xgJunk;
// the boot before's record, as this boot found it (xgJunk is cleared for this boot's core 1)
[[gnu::used, gnu::section(".noInit.xgLast")]] XgJunk volatile xgLast;
[[gnu::used, gnu::section(".noInit.xgBoots")]] std::uint32_t volatile xgBoots;
[[gnu::used, gnu::section(".noInit.xgArmedAtReset")]] std::uint32_t volatile xgArmedAtReset;
// the .noInit words above hold a record only behind this boot's own word: a reset that cleared or scrambled SRAM
// (power-on, the RUN pin) leaves them random - the boot then starts with an empty record and boot 1
[[gnu::used, gnu::section(".noInit.xgMagic")]] std::uint32_t volatile xgMagic;
[[gnu::used]] std::uint32_t volatile xgRequest;
// the table's address for core 1's RAM loop: a constant would put a flash literal into it
[[gnu::used]] std::uint32_t volatile xgTable;
}

namespace {
// core 1's loop, in RAM: only its data reads go to the flash
[[noreturn,
  KVASIR_RAM_FUNC_ATTRIBUTES]] void
readFlashForever() {
    KVASIR_RAM_FUNC_MARK();
    auto const cached   = xgTable;
    auto const uncached = cached - xipBase + xipNoCache;
    for(std::uint32_t round = 0;; ++round) {
        auto const base = (round & 1U) != 0 ? uncached : cached;
        for(std::uint32_t i = 0; i != words; ++i) {
            auto const got = Kvasir::Memory::load<std::uint32_t>(base + 4U * i);
            if(got != valueAt(i)) {
                if(xgJunk.count == 0) {
                    xgJunk.at       = Kvasir::Register::readWhole(TimerRawL::FULLREGISTER);
                    xgJunk.address  = static_cast<std::uint32_t>(base + 4U * i);
                    xgJunk.got      = got;
                    xgJunk.expected = valueAt(i);
                }
                xgJunk.count = xgJunk.count + 1U;
            }
            if((i & 0xFFU) == 0) {
                xgJunk.alive = Kvasir::Register::readWhole(TimerRawL::FULLREGISTER);
            }
        }
        xgJunk.rounds = round + 1U;
    }
}

bool guardArmed() { return Kvasir::CoreResetGuard::armed(); }

[[noreturn]] void sysResetReq(bool disarm) {
    if(disarm) {
        apply(write(Kvasir::Peripheral::WATCHDOG::Registers<>::SCRATCH4::FULLREGISTER,
                    Kvasir::Register::value<0>()));
    }
    xgArmedAtReset = guardArmed() ? 1U : 0U;
    uc_log::drain();   // this boot's lines out first (bounded; nothing without a printer)
    Kvasir::Core::dsb();
    // Armv8-M DDI0553B.y D1.2.3 AIRCR: VECTKEY 0x05FA, SYSRESETREQ bit 2
    apply(Kvasir::SystemControl::SystemReset{});   // AIRCR = VECTKEY | SYSRESETREQ
    Kvasir::Core::dsb();
    while(true) {}
}
}   // namespace

void TakeRecord::runtimeInit() {
    constexpr std::uint32_t magic = 0x7C61'B007U;
    if(xgMagic != magic) {
        xgJunk.count    = 0;
        xgJunk.address  = 0;
        xgJunk.got      = 0;
        xgJunk.expected = 0;
        xgJunk.at       = 0;
        xgJunk.alive    = 0;
        xgJunk.rounds   = 0;
        xgBoots         = 0;
        xgArmedAtReset  = 2;
        xgMagic         = magic;
    }
    xgLast.count    = xgJunk.count;
    xgLast.address  = xgJunk.address;
    xgLast.got      = xgJunk.got;
    xgLast.expected = xgJunk.expected;
    xgLast.at       = xgJunk.at;
    xgLast.alive    = xgJunk.alive;
    xgLast.rounds   = xgJunk.rounds;
    xgJunk.count    = 0;
    xgJunk.address  = 0;
    xgJunk.got      = 0;
    xgJunk.expected = 0;
    xgJunk.at       = 0;
    xgJunk.alive    = 0;
    xgJunk.rounds   = 0;
}

[[noreturn]] void core1Main() {
    xgTable = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(table.data()));
    readFlashForever();
}

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    xgBoots = xgBoots + 1U;

    UC_LOG_I(
      "XG|BOOT|{}|guard armed now={}|at the reset={}|junk={}|first at {:#010x} got {:#010x} "
      "expected "
      "{:#010x}|timer {} alive {}|rounds {}",
      xgBoots,
      guardArmed(),
      xgArmedAtReset,
      xgLast.count,
      xgLast.address,
      xgLast.got,
      xgLast.expected,
      xgLast.at,
      xgLast.alive,
      xgLast.rounds);
    xgArmedAtReset
      = 2;   // 2: no reset through sysResetReq since (the host's own resets leave it so)

    HW::Every<Clock> blink{500ms};
    HW::Every<Clock> alive{1s};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        if(alive.due()) { UC_LOG_I("XG|ALIVE|rounds {}|junk {}", xgJunk.rounds, xgJunk.count); }
        if(auto const request = xgRequest; request != 0) {
            xgRequest = 0;
            if(request == 1 || request == 2) { sysResetReq(request == 2); }
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
