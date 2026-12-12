// 129_core_reset_guard: RP2040 only. A reset of core 0 alone (AIRCR.SYSRESETREQ) while core 1 runs from flash -
// made a clean boot by Kvasir::CoreResetGuard (chip_rp2040 chip/CoreResetGuard.hpp), and reported as what it was.
//
// What it shows
//   - Kvasir::CoreResetGuard, armed by Core1 (SecondaryCore) with no line of its own: it arms the boot ROM's watchdog
//     boot vector (RP2040 datasheet 2.8.1.1) with a routine in SRAM5 that, after a reset of core 0 alone, parks core 1,
//     stops DMA and flushes the XIP cache before the boot ROM reads boot2 - without it such a reset under flash traffic
//     from core 1 can leave the boot ROM waiting on the flash interface for good, or wrong XIP cache lines for a boot
//   - PM::resetCause() = core_reset after such a reset (REASON and CHIP_RESET do not change on it; the routine carries
//     what it saw in WATCHDOG SCRATCH3), and a watchdog timeout / a Bootrom::reboot() still reported as themselves
//     although the routine runs on the way through every non-POR reset
//   - core 1 (core1Main, in flash on purpose) fetching code and a table from flash all the time: the traffic that
//     made such a reset fail
//   - _LINKER_image_end_flash_ (Kvasir_SDK common.ld, moved by chip_rp2040 chip.ld): the end of the flash image lies
//     past the routine's load image, which follows .data's - what Flash::Region::outsideImage() compares a region with
//
// The tour, started by the host: `kvasir_bench.py poke <tree> 129_core_reset_guard_<variant> crgRequest 1`
//   1 SYSRESETREQ from core 0, core 1 running: expect core_reset
//   2 a watchdog timeout (announced to the printer, which must stay off the RP2040 while it reboots): expect
//     watchdog_timer
//   3 Kvasir::Bootrom::reboot() (Kvasir's own reboot skips the routine): expect watchdog_force
//   4..23 SYSRESETREQ again, twenty times: each must boot and say core_reset
// then `CRG|DONE|ok=23|failed=0`. `crgRequest 2` is one SYSRESETREQ outside a tour (the boot logs its cause), 3 one
// announced watchdog timeout.
// Host scripts read `crgLastCause` (PM::ResetCause + 1, 0 before main) and `crgBoots` over SWD.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/CoreResetGuard.hpp>
#include <chrono>
#include <core/Barrier.hpp>
#include <cstdint>
#include <kvasir/Port/LinkerSymbols.hpp>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <span>
#include <string_view>
#include <uc_log/Runtime.hpp>

using namespace std::chrono_literals;

// TIMER: one counter for the chip, readable from both cores (HWConfigCommon.hpp)
using Clock = HW::TimerClock;

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

// in flash, not KVASIR_CORE1_CODE: its fetches are the point
[[noreturn]] void core1Main();

using Core1 = Kvasir::Startup::
  SecondaryCore<&core1Main, Kvasir::Startup::LaunchTimeout<Clock, 2000>, Core1FaultHandler>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Core1>;

namespace {
// The watchdog for step 2: no pause on debug - a printer reads RTT over SWD all the time
struct WatchdogConfig {
    static constexpr auto clockSpeed   = HW::crystalSpeed;
    static constexpr auto overrunTime  = 200ms;
    static constexpr bool pauseOnDebug = false;
};

using Watchdog = Kvasir::Watchdog<WatchdogConfig>;

using Cause = Kvasir::PM::ResetCause;

// .noInit: survives every reset. `expect` is the cause the step that ends this boot asks the next one to report
// (Cause + 1; 0: no step pending - a boot nobody planned, which ends a tour).
struct Tour {
    static constexpr std::uint32_t magicValue = 0x4352'4754U;   // "CRGT"
    std::uint32_t                  magic;
    std::uint32_t                  step;
    std::uint32_t                  expect;
    std::uint32_t                  ok;
    std::uint32_t                  failed;
    std::uint32_t listened;   // a printer listened for announcements in a boot of this tour
};

[[gnu::section(".noInit")]] Tour volatile tour;

constexpr std::uint32_t steps = 23;

constexpr std::uint32_t code(Cause c) { return static_cast<std::uint32_t>(c) + 1U; }

// core 1's load: a checksum over a table in flash, and float arithmetic (the helpers are in flash too)
constexpr auto table = [] {
    std::array<std::uint32_t, 4096> t{};
    for(std::size_t i = 0; i < t.size(); ++i) {
        t[i] = static_cast<std::uint32_t>(i * 2654435761U);
    }
    return t;
}();
}   // namespace

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::Watchdog;
};

// read by host scripts (gnu::used: nothing in the image reads them; .bss: data symbols the tools find)
extern "C" {
extern std::uint32_t volatile crgRequest;
extern std::uint32_t volatile crgLastCause;
extern std::uint32_t volatile crgBoots;
extern std::uint32_t volatile crgCore1Rounds;
[[gnu::used]] std::uint32_t volatile crgRequest;
[[gnu::used]] std::uint32_t volatile crgLastCause;
[[gnu::used,
  gnu::section(".noInit.crgBoots")]] std::uint32_t volatile crgBoots;   // counts across resets
[[gnu::used]] std::uint32_t volatile crgCore1Rounds;
// the XIP cache check over the tour (xipCheck below): checks, checks that found wrong lines, wrong words, the first
// wrong address, the step of the boot that found it
extern std::uint32_t volatile crgXip[5];
[[gnu::used, gnu::section(".noInit.crgXip")]] std::uint32_t volatile crgXip[5];
}

[[noreturn]] void core1Main() {
    float acc = 1.0F;
    while(true) {
        std::uint32_t sum = 0;
        for(auto const v : std::span{table}) { sum = sum * 31U + v; }
        acc            = acc * 1.000'001F + static_cast<float>(sum % 1000U) / 7.0F;
        crgCore1Rounds = crgCore1Rounds + 1U + (acc < 0.0F ? 1U : 0U);
    }
}

namespace {
// The XIP cache against the flash, by the image itself (no probe): each word of the image read through the
// cache-check alias 0x11... (a hit gives the cached line, a miss reads the flash and allocates nothing) and the bypass
// alias 0x13... (RP2040 datasheet 2.6.3.1). A difference is a cache line holding wrong data - what CoreResetGuard is
// there to prevent. FirstInitStep flushed the cache at this boot's start, so a wrong line was filled during this boot.
void xipCheck() {
    auto end = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&_LINKER_text_end_));
    asm("" : "+r"(end));
    std::uint32_t wrong = 0;
    std::uint32_t first = 0;
    for(std::uint32_t offset = 0; offset < (end & 0x00FF'FFFCU); offset += 4U) {
        auto const cached   = Kvasir::Memory::load<std::uint32_t>(0x1100'0000U + offset);
        auto const uncached = Kvasir::Memory::load<std::uint32_t>(0x1300'0000U + offset);
        if(cached != uncached) {
            if(wrong == 0) { first = 0x1000'0000U + offset; }
            ++wrong;
        }
    }
    crgXip[0] = crgXip[0] + 1U;
    if(wrong != 0) {
        if(crgXip[1] == 0) {
            crgXip[3] = first;
            crgXip[4] = tour.step;
        }
        crgXip[1] = crgXip[1] + 1U;
        crgXip[2] = crgXip[2] + wrong;
        UC_LOG_W("CRG|XIP|{} wrong words in the XIP cache, first at {:#x}", wrong, first);
    }
}

[[noreturn]] void sysResetReq() {
    Kvasir::Core::dsb();
    apply(Kvasir::SystemControl::SystemReset{});   // AIRCR = VECTKEY | SYSRESETREQ
    Kvasir::Core::dsb();
    while(true) {}
}

// the step that ends this boot, and the cause it asks the next boot to report
[[noreturn]] void takeStep(std::uint32_t step) {
    // A printer that listened in this tour reconnects after every reset; a reset during that reconnect is not
    // announced, and the J-Link DLL then parks the RP2040 in its boot ROM. So wait, bounded, until it listens again.
    // `listened` is sticky over the tour: a boot that drains fast could otherwise reset before the printer is back.
    if(tour.listened != 0) { (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000); }
    // the step and its cause first: a reset that comes before the step's own (a probe's recovery during the drain)
    // is judged as this step, and the tour goes on from the next boot
    tour.step   = step;
    tour.expect = code(step == 2   ? Cause::watchdogTimer
                       : step == 3 ? Cause::watchdogForce
                                   : Cause::coreReset);
    if(Kvasir::AnnouncedReset::printerListening()) { tour.listened = 1U; }
    // this boot's lines out first: a reset re-initialises the log rings before the printer read them (bounded; nothing
    // without a printer). Not an announced reset - the printer must see these resets as they come.
    xipCheck();
    uc_log::drain();
    if(step == 2) {
        // the printer stays off the chip through the reboot (an RP2040 probe access while it reboots parks it in the
        // boot ROM): the timeout plus the boot after it
        (void)Kvasir::AnnouncedReset::announce(1'500);
        Watchdog::arm();
        while(true) {}   // never fed
    }
    if(step == 3) { Kvasir::Bootrom::reboot(); }
    sysResetReq();
}

// The routine's load image is the last thing in flash: the image end must lie right behind it, past .data's load end
void imageEndCheck() {
    using Kvasir::Startup::linkerAddress;
    auto const end      = linkerAddress<_LINKER_image_end_flash_>();
    auto const guardEnd = linkerAddress<_LINKER_INTERN_core_reset_guard_load_>()
                        + (linkerAddress<_LINKER_INTERN_core_reset_guard_end_>()
                           - linkerAddress<_LINKER_INTERN_core_reset_guard_start_>());
    auto const dataEnd  = linkerAddress<_LINKER_data_end_flash_>();
    bool const good     = end == guardEnd && end > dataEnd;
    UC_LOG_I("CRG|IMAGE|end={:#010x}|guard load end={:#010x}|data load end={:#010x}|{}",
             end,
             guardEnd,
             dataEnd,
             good ? std::string_view{"ok"} : std::string_view{"FAIL"});
}
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    crgLastCause = code(cause);
    crgBoots     = crgBoots + 1U;
    Watchdog::disarm();
    xipCheck();
    imageEndCheck();

    UC_LOG_I("CRG|BOOT|cause={}|guard armed={}", cause, Kvasir::CoreResetGuard::armed());

    if(tour.magic == Tour::magicValue && tour.expect != 0) {
        bool const good = tour.expect == code(cause);
        if(good) {
            tour.ok = tour.ok + 1;
        } else {
            tour.failed = tour.failed + 1;
        }
        UC_LOG_I("CRG|STEP|{}|expected {}|got {}|{}",
                 tour.step,
                 static_cast<Cause>(tour.expect - 1U),
                 cause,
                 good ? std::string_view{"ok"} : std::string_view{"FAIL"});
        tour.expect = 0;
        if(tour.step < steps) { takeStep(tour.step + 1U); }
        UC_LOG_I("CRG|DONE|ok={}|failed={}", tour.ok, tour.failed);
    }

    HW::Every<Clock> blink{500ms};
    HW::Every<Clock> alive{1s};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        if(alive.due()) { UC_LOG_I("CRG|ALIVE|core 1 rounds {}", crgCore1Rounds); }
        if(auto const request = crgRequest; request != 0) {
            crgRequest = 0;
            if(request == 1) {
                tour.magic    = Tour::magicValue;
                tour.ok       = 0;
                tour.failed   = 0;
                tour.listened = 0;
                for(auto& word : crgXip) { word = 0; }
                takeStep(1);
            }
            if(request == 2) { sysResetReq(); }
            if(request == 3) {   // one watchdog timeout outside a tour, announced
                (void)Kvasir::AnnouncedReset::announce(1'500);
                Watchdog::arm();
                while(true) {}   // a hang on purpose: no turn at all, not even the chip entries'
            }
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
