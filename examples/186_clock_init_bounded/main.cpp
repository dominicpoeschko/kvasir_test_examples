// 186_clock_init_bounded: every wait of the RP clock init is bounded, and a clock init that keeps failing at boot ends
// in a degraded boot - in every RP image - that switches the tree up once the sources come back. A crystal that does
// not start or a PLL that does not lock makes the init give up instead of hanging; Kvasir::Clocks::initResult() reads
// from the registers where it stopped; at boot the image panics (Cause::clockInit) and reboots - up to
// Clocks::DegradedBoot's limit, then the next boot runs on a degraded tree, as far down as the failure needs, and its
// main loop retries the crystal and the PLLs. A DMA channel paced by the DMA's own timer breaks one source on purpose,
// over and over, while an init runs - a healthy board cannot be made to fail otherwise (HW::ClockSaboteur,
// common/ClockSaboteur.hpp; on the RP2350 it opens ACCESSCTRL for the DMA while it runs). A tour across FailedBoots + 3
// boots; judges itself: CLKINIT|CHECK|..., then CLKINIT|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Clocks::initResult() / initFinished() (chip/rp_common/clock_config.hpp): `ok` after the boot, read back
//     from the registers after initMemory() - coreClockInit() writes registers only, no variable
//   - the bounds (chip/rp_common/WaitBounds.hpp): Chip::XoscStableBoundFor<the default XoscMeasured> counted at the clk_ref ceiling on the ring
//     oscillator (the wait runs on it), Chip::PllLockBound<Hz> at the clock the lock wait runs on (PLL_SYS on the
//     crystal); clk_ref on the ROSC divided to that ceiling (Clocks::onRingOscillator, from ROSC.DIV)
//   - at run time (interrupts masked, the flash on the timing that reads at any clk_sys, as the resus handler runs
//     it): PLL_SYS powered down as fast as the init powers it up -> `PLL_SYS did not lock`, clk_sys left on clk_ref =
//     the crystal (12 MHz, the TIMER true), after the bound; the crystal switched off the same way -> `crystal
//     oscillator not stable`, clk_sys on the ROSC; each time a second, undisturbed init repairs the tree (`ok`)
//   - Clocks::DegradedBoot is not in the list: the chip adds it to every Startup list (Startup::ChipEntries,
//     chip/rp_common/DegradedBoot.hpp) for the list's ClockSettings - here BootClockSettings, derived from the board's
//     DefaultClockSettings::Settings, so its tree degrades by Settings' degradedClockInit
//   - at boot, the crystal: WATCHDOG SCRATCH0 tells the image's ClockSettings to break the crystal during the next
//     FailedBoots + 1 boots' own inits. Each of the first FailedBoots gives up, DefaultClockSettings::
//     peripheryClockInit() raises Panic::Cause::clockInit (detail = the InitResult), whose default reaction records it
//     and reboots; DegradedBoot counts them in .noInit. The next one runs on the ring oscillator (clk_ref divided to
//     the crystal's frequency at most: the TIMER's and the watchdog's ticks slow, never fast), the boot report says why
//     ("boot: clocks degraded: ..."), and DegradedBoot::turn() in the main loop tries the crystal and the PLLs on a
//     backoff - failing while the example keeps the crystal off, switching the tree up live once it is let start
//   - RP2350: the degraded boot's peripheryClockInit() sets the flash's read mode up at boot and keeps the boot's QMI
//     divider, so the switch-up writes M0_TIMING.CLKDIV only: M0_RFMT / M0_RCMD / the rest of M0_TIMING read the same
//     before and after it
//   - at boot, PLL_SYS alone, right after that switch-up: the next boot's init breaks only PLL_SYS. No boot finished
//     its init since the crystal's failures, so it runs degraded at once (no panic) - on the crystal, which runs:
//     clk_ref and clk_sys on the XOSC, the TIMER's tick exact; its tries fail while PLL_SYS is kept down, then it
//     switches up
//   - USB: a CDC device whose host gave up on it while clk_usb ran from the ROSC or the crystal is taken off the bus
//     after each switch-up and put back (USB::Rp::Reattach, the D+ pull-up): the host enumerates it again. Judged when
//     a host enumerated it at the tour's start (a board without a USB cable skips it)
#include "Board.hpp"
#include "ClockSaboteur.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/ClockOutput.hpp>
#include <chip/rp_common/SerialNumber.hpp>
#include <chrono>
#include <cmake_git_version/version.hpp>
#include <cstdint>
#include <kvasir/Devices/USB/CdcAcm.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>
#include <type_traits>
#include <utility>

using namespace std::chrono_literals;

using Clock
  = HW::TimerClock;   // counts clk_ref: true while clk_sys is on the crystal, unlike SysTick

namespace {
using WD     = Kvasir::Peripheral::WATCHDOG::Registers<>;
using Clk    = Kvasir::Peripheral::CLOCKS::Registers<>;
using Result = Kvasir::Clocks::InitResult;

// Boots in a row whose clock init fails before the next runs degraded: DegradedBoot's default, named
constexpr std::uint32_t failedBoots = 3;

// WATCHDOG SCRATCH0: "break the crystal (CrystalMagic) / PLL_SYS (PllMagic) during the clock init of the next n boots",
// the magic in bits 31:8 and n in bits 7:0 (the boot ROM leaves the word alone across a watchdog reboot, RP2040
// datasheet 4.7.4, RP2350 7.3.1; the library's owners table in rp_common WatchdogBoot.hpp leaves SCRATCH0 free)
constexpr std::uint32_t crystalMagic = 0xC10C'B000U;
constexpr std::uint32_t pllMagic     = 0xC10C'B100U;
constexpr std::uint32_t bootsMask    = 0xFFU;
}   // namespace

// One channel, no callbacks (abort() and start() are register writes then: the boot's case runs before
// initMemory()).
struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 0;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

using Saboteur = HW::ClockSaboteur<Dma, Dma::Channel::ch0>;

// The image's clock init: the board's, and while SCRATCH0 counts boots to break (left by the tour) the crystal or
// PLL_SYS broken while it runs. Registers only, as every coreClockInit (it runs before initMemory()). The rest of its
// tree - how a boot is judged, how it degrades, the switch-up - is the board's Settings', inherited.
struct BootClockSettings : HW::ClockSettings {
    static void coreClockInit() {
        auto const word  = Kvasir::Register::readWhole(WD::SCRATCH0::FULLREGISTER);
        auto const magic = word & ~bootsMask;
        if((magic != crystalMagic && magic != pllMagic) || (word & bootsMask) == 0) {
            HW::ClockSettings::coreClockInit();
            return;
        }
        Kvasir::Register::writeWhole(WD::SCRATCH0::FULLREGISTER, word - 1);   // one boot fewer
        apply(Dma::powerClockEnable);   // FirstInitStep holds the DMA in reset
        Kvasir::Rp::Block<Dma::Regs>::waitResetDone();
        auto const s = magic == pllMagic ? Saboteur::breakPllSys() : Saboteur::breakCrystal();
        HW::ClockSettings::coreClockInit();   // gives up at the broken source's bound
        Saboteur::stop(s);
    }
};

// What the chip adds to the list below for its ClockSettings (Startup::ChipEntries): named for its report()
using Degraded = Kvasir::Clocks::DegradedBoot<BootClockSettings>;

struct UsbConfig {
    static constexpr auto manufacturerString = "Kvasir examples";
    static constexpr auto productString      = CMakeGitVersion::Target::Name;
    static constexpr auto serialNumberString = []() { return Kvasir::serialNumberString(); };
    static constexpr auto productVersionBcd  = 0x0100;
    static constexpr auto vendorId           = 0x2e8a;   // Raspberry Pi
    static constexpr auto productId          = 0x000a;   // Pico SDK CDC: the stock driver binds
};

using Usb = Kvasir::USB::CdcAcm<HW::UsbBackend, Clock, UsbConfig>;

using Startup = Kvasir::Startup::Startup<BootClockSettings,
                                         HW::SystickClock,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Usb>;

namespace {
using Fc = Kvasir::Clocks::FrequencyCounter<HW::crystalSpeed>;

// The tour's place, kept in .noInit across the reboots it makes.
struct Tour {
    static constexpr std::uint32_t magicValue  = 0xC10C'7041U;
    static constexpr std::uint32_t expectValue = 0xC10C'E8EDU;   // a reboot of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t next;      // 1: the crystal's broken boots, 2: PLL_SYS's broken boot, 0: none
    std::uint32_t usbHost;   // 1: a host enumerated the USB device at the tour's start
    std::uint32_t ok;
    std::uint32_t fail;
};

// volatile: uninitialised and read back after a reset
[[gnu::section(".noInit")]] Tour volatile tour;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("CLKINIT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

struct Broken {
    Result                    broken;      // initResult() after the disturbed init
    Result                    repaired;    // after the undisturbed one
    std::chrono::microseconds took;        // the disturbed init, on the TIMER
    std::uint32_t             khzBroken;   // clk_sys then (counted against clk_ref)
    std::uint32_t             khzAfter;    // clk_sys after the repair
    std::uint32_t             refDiv;      // CLK_REF_DIV after the disturbed init
};

// The board's clock init twice at run time, as the resus handler runs it (interrupts masked), the first with `brk`
// breaking a source while it runs; then the flash's final timing back (RP2350: peripheryClockInit, as at boot).
// coreClockInit's flashInit() raises the QMI divider to the boot one before it switches clk_sys, and at 150 MHz the
// final sample delay is the boot one (rxdelay 2, clock_config.hpp flashTiming): the flash reads at the crystal and
// the ROSC as at the full clock.
static_assert(HW::clockSpeedValue <= 150'000'000,
              "a faster clk_sys has a later final sample delay: switch the flash to the resus's "
              "clk_ref timing first");

template<typename Break>
Broken initUnder(Break brk) {
    Broken     b{};
    auto const irqs = Kvasir::Core::IrqState::saveAndMask();
    auto const t0   = Clock::now();
    auto const s    = brk();
    HW::ClockSettings::coreClockInit();
    Saboteur::stop(s);
    b.took      = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
    b.broken    = Kvasir::Clocks::initResult();
    b.refDiv    = get<0>(apply(read(Clk::CLK_REF_DIV::_int)));
    b.khzBroken = Fc::measure(Kvasir::Clocks::Source::clkSys).khz;
    HW::ClockSettings::coreClockInit();
    b.repaired = Kvasir::Clocks::initResult();
    b.khzAfter = Fc::measure(Kvasir::Clocks::Source::clkSys).khz;
    if(b.repaired == Result::ok) { HW::ClockSettings::peripheryClockInit(); }
    irqs.restore();
    return b;
}

constexpr std::uint32_t wantKhz    = static_cast<std::uint32_t>(HW::clockSpeedValue / 1000);
constexpr std::uint32_t crystalKhz = static_cast<std::uint32_t>(HW::crystalSpeed / 1000);

constexpr bool near(std::uint32_t khz,
                    std::uint32_t want) {
    return khz > want - want / 100U && khz < want + want / 100U;
}

// ROSC.DIV's divisor (0xaa0 / 0xaa00 + div, Rp::ChipTraits)
std::uint32_t roscDivisor() {
    using Div                    = Kvasir::Peripheral::ROSC::Registers<>::DIV;
    constexpr std::uint32_t pass = std::to_underlying(Div::DIVVal::pass);
    std::uint32_t const     raw  = std::to_underlying(get<0>(apply(read(Div::div))));
    if(raw < pass || raw - pass > Kvasir::Rp::ChipTraits::roscDivMax) {
        return Kvasir::Rp::ChipTraits::roscDivOfOther;
    }
    return raw == pass ? Kvasir::Rp::ChipTraits::roscDivOfZero : raw - pass;
}

// CLK_x_SELECTED is one-hot over CTRL.SRC (RP2040 datasheet Tables 223/226, RP2350 Tables 590/593)
bool sysOnRef() {
    return get<0>(apply(read(Clk::CLK_SYS_SELECTED::clk_sys_selected)))
        == 1U << std::to_underlying(Clk::CLK_SYS_CTRL::SRCVal::clk_ref);
}

bool refOnRosc() {
    return get<0>(apply(read(Clk::CLK_REF_SELECTED::clk_ref_selected)))
        == 1U << std::to_underlying(Clk::CLK_REF_CTRL::SRCVal::rosc_clksrc_ph);
}

bool refOnXosc() {
    return get<0>(apply(read(Clk::CLK_REF_SELECTED::clk_ref_selected)))
        == 1U << std::to_underlying(Clk::CLK_REF_CTRL::SRCVal::xosc_clksrc);
}

// The TIMER's tick: clk_ref cycles per microsecond tick (RP2350 TICKS TIMER0_CYCLES, RP2040 WATCHDOG.TICK CYCLES)
std::uint32_t timerTickCycles() {
#ifdef KVASIR_CHIP_RP2350
    return get<0>(
      apply(read(Kvasir::Peripheral::TICKS::Registers<>::TIMER0_CYCLES::timer0_cycles)));
#else
    return get<0>(apply(read(WD::TICK::cycles)));
#endif
}

// The main loop (DegradedBoot::turn) until `done` holds or `limit` passed on the TIMER
template<typename Done>
bool loopUntil(Done                      done,
               std::chrono::milliseconds limit) {
    auto const until = Clock::now() + limit;
    while(!done()) {
        if(!(Clock::now() < until)) { return false; }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
    return true;
}

// PLL_SYS's lock wait runs with clk_sys on the crystal: its bound in polls at that clock
using PllSysLockBound = Kvasir::Chip::PllLockBound<HW::crystalSpeed>;

// After a switch-up: the USB device off the bus and back (DegradedBoot's re-attach), then the host's enumeration
// (SET_CONFIGURATION), the main loop turning. Judged when a host enumerated the device at the tour's start.
void judgeReattach(std::string_view tree) {
    bool const off = Degraded::report().reattaching;
    if(tour.usbHost == 0) {
        UC_LOG_I(
          "CLKINIT|USB|no host enumerated the device at the tour's start: the re-attach after {} "
          "is not judged",
          tree);
        return;
    }
    bool const back
      = loopUntil([] { return !Degraded::report().reattaching && Usb::isConfigured(); }, 10s);
    UC_LOG_I("CLKINIT|USB|after the switch-up from {}: off the bus {}, enumerated again {}",
             tree,
             off,
             back);
    judge(off && back,
          "the USB device re-attaches after the switch-up: the host enumerates it again");
}

#ifdef KVASIR_CHIP_RP2350
// The flash's read format, command and timing (QMI M0_RFMT, M0_RCMD, M0_TIMING): the degraded boot's
// peripheryClockInit sets the read mode up and keeps the boot's divider, so the switch-up changes M0_TIMING.CLKDIV only
// - the one field the QMI takes while it fetches: no XIP-off quad enable, no mode change, no other timing field while
// another core could fetch from flash
struct ReadMode {
    using Qmi = Kvasir::Peripheral::QMI::Registers<0>;
    std::uint32_t rfmt;
    std::uint32_t rcmd;
    std::uint32_t timing;

    [[nodiscard]] bool sameBut(ReadMode const& o) const {
        constexpr std::uint32_t divMask
          = std::remove_cvref_t<decltype(Qmi::M0_TIMING::clkdiv)>::mask;
        return rfmt == o.rfmt && rcmd == o.rcmd && (timing & ~divMask) == (o.timing & ~divMask);
    }
};

ReadMode readMode() {
    using Qmi = ReadMode::Qmi;
    return ReadMode{Kvasir::Register::readWhole(Qmi::M0_RFMT::FULLREGISTER),
                    Kvasir::Register::readWhole(Qmi::M0_RCMD::FULLREGISTER),
                    Kvasir::Register::readWhole(Qmi::M0_TIMING::FULLREGISTER)};
}
#endif
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // a copy of the record before logBoot() reports and clears it
    auto const last = Kvasir::Panic::lastPanic.load();
    Kvasir::Boot::logBoot(cause);   // on a degraded boot with its "boot: clocks degraded" line

    bool const tourBoot
      = tour.magic == Tour::magicValue && tour.next != 0 && tour.expect == Tour::expectValue;
    std::uint32_t const series = tourBoot ? tour.next : 0U;
    tour.expect                = 0;
    tour.next                  = 0;

    if(series == 0) {
        tour.magic   = Tour::magicValue;
        tour.usbHost = 0;
        tour.ok      = 0;
        tour.fail    = 0;
        UC_LOG_I("186_clock_init_bounded: reset cause {}: the tour starts", cause);
        UC_LOG_I(
          "CLKINIT|BOUNDS|XOSC stable: {} polls (100 ms at {} Hz, clk_ref's ceiling on the "
          "ROSC)|PLL_SYS "
          "lock: {} polls (10 ms at {} Hz, the crystal)",
          Kvasir::Chip::XoscStableBoundFor<Kvasir::Clocks::XoscMeasured::startupMs>::polls,
          Kvasir::Rp::ChipTraits::clkRefOnRoscHzCeiling,
          PllSysLockBound::polls,
          HW::crystalSpeed);

        // 1. the boot's init finished
        auto const atBoot = Kvasir::Clocks::initResult();
        auto const khz    = Fc::measure(Kvasir::Clocks::Source::clkSys).khz;
        UC_LOG_I("CLKINIT|boot: initResult {}, clk_sys {} kHz", Kvasir::Clocks::name(atBoot), khz);
        judge(atBoot == Result::ok && Kvasir::Clocks::initFinished() && !Kvasir::Clocks::degraded()
                && !Degraded::report().degraded && near(khz, wantKhz),
              "the boot's clock init finished: initResult ok, clk_sys at full speed, not degraded");

        // the USB host, if the board has one: the re-attach checks below are judged only then
        tour.usbHost = loopUntil([] { return Usb::isConfigured(); }, 5s) ? 1U : 0U;
        UC_LOG_I("CLKINIT|USB|a host enumerated the device: {}", tour.usbHost != 0);

        // 2. a PLL that does not lock
        auto const pll = initUnder(&Saboteur::breakPllSys);
        UC_LOG_I(
          "CLKINIT|PLL_SYS broken: initResult {} after {} us, clk_sys {} kHz; repaired: {}, {} kHz",
          Kvasir::Clocks::name(pll.broken),
          pll.took.count(),
          pll.khzBroken,
          Kvasir::Clocks::name(pll.repaired),
          pll.khzAfter);
        judge(
          pll.broken == Result::pllSysNotLocked && pll.took >= 10ms && pll.took < 500ms
            && near(pll.khzBroken, crystalKhz),
          "a PLL that does not lock: the init gives up after its bound, clk_sys on the crystal");
        judge(pll.repaired == Result::ok && near(pll.khzAfter, wantKhz),
              "the next init repairs the tree");

        // 3. a crystal that does not start (clk_ref on the ROSC meanwhile: the TIMER and the frequency counter count
        //    it, so neither a time nor a frequency here), clk_ref divided to its ceiling there
        auto const          xosc = initUnder(&Saboteur::breakCrystal);
        std::uint32_t const div  = roscDivisor();
        UC_LOG_I(
          "CLKINIT|crystal broken: initResult {}, clk_ref on the ROSC at ROSC.DIV {} / CLK_REF_DIV "
          "{}; repaired: "
          "{}, {} kHz",
          Kvasir::Clocks::name(xosc.broken),
          div,
          xosc.refDiv,
          Kvasir::Clocks::name(xosc.repaired),
          xosc.khzAfter);
        judge(xosc.broken == Result::xoscNotStable,
              "a crystal that does not start: the init gives up");
        // clk_ref = the ROSC's ceiling / (ROSC.DIV x CLK_REF_DIV) <= clk_ref's ceiling
        judge(xosc.refDiv >= 1
                && std::uint64_t{xosc.refDiv} * div * Kvasir::Rp::ChipTraits::clkRefOnRoscHzCeiling
                     >= Kvasir::Rp::ChipTraits::roscBaseHzCeiling,
              "clk_ref on the ROSC divided to its ceiling");
        judge(xosc.repaired == Result::ok && near(xosc.khzAfter, wantKhz),
              "the next init repairs the tree");

        // 4. the same at boot: the next FailedBoots + 1 boots' own inits break the crystal, the first FailedBoots panic
        //    and reboot, the next runs degraded. The printer is asked to stay away for 30 s: the broken boots run on
        //    the ROSC, and their reboots must not fall into the printer's reconnect (an unannounced reboot into a
        //    J-Link that reconnects parks the RP2040). Their own lines are not seen then; their records are, at the
        //    degraded boot
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);   // a flash's reconnect first
        UC_LOG_I(
          "CLKINIT|STEP|the next {} boots break the crystal during their clock init: {} panic, "
          "then one runs "
          "degraded",
          failedBoots + 1,
          failedBoots);
        auto const until = Clock::now() + 50ms;   // the line leaves before the reboot
        while(Clock::now() < until) {}
        tour.next   = 1;
        tour.expect = Tour::expectValue;
        Kvasir::Register::writeWhole(WD::SCRATCH0::FULLREGISTER, crystalMagic | (failedBoots + 1));
        (void)Kvasir::AnnouncedReset::announce(30'000);
        Kvasir::Chip::reboot();
    }

    // A degraded boot: the printer back first (the broken boots' reboots asked it to stay away)
    (void)Kvasir::AnnouncedReset::waitForPrinter(40'000'000);

    if(series == 1) {
        if(last) {
            UC_LOG_I(
              "CLKINIT|previous boot: panic {}, detail {} ({}), at {} us of the TIMER, {} since "
              "the "
              "last report",
              std::string_view{Kvasir::Panic::name(static_cast<Kvasir::Panic::Cause>(last->cause))},
              last->detail,
              Kvasir::Clocks::name(static_cast<Result>(last->detail)),
              last->timeUs(),
              last->count);
        } else {
            UC_LOG_E("CLKINIT|previous boot: no panic record");
        }
        judge(
          last && static_cast<Kvasir::Panic::Cause>(last->cause) == Kvasir::Panic::Cause::clockInit
            && last->detail == static_cast<std::uint32_t>(Result::xoscNotStable)
            && last->count == failedBoots,
          "the broken boots before this one panicked: clock init failed, the crystal not stable, "
          "FailedBoots of them");
        // The first broken boot's init stopped at the crystal, before the TIMER's tick: the TIMER was still in reset
        // when the panic came. The record's time (Port::FreeRunningUs, the TIMER) is not 0 only if clockInitFailed
        // released it before the log line and the record - the TIMER then counts from that release, on the ROSC.
        judge(last && last->timeUs() != 0,
              "the clock-init panic released the TIMER first: the record's TIMER time is not 0");

        // 5. this boot runs degraded: on the ROSC, clk_ref divided to the crystal's frequency at most (the TIMER's and
        //    the watchdog's ticks never shorter than their microsecond); the counter sees clk_sys equal to clk_ref
        auto const          r0     = Degraded::report();
        auto const          khz    = Fc::measure(Kvasir::Clocks::Source::clkSys).khz;
        std::uint32_t const div    = roscDivisor();
        std::uint32_t const refDiv = get<0>(apply(read(Clk::CLK_REF_DIV::_int)));
        UC_LOG_I(
          "CLKINIT|degraded: {}, on {}, cause {}, after {} failed boots; initResult {}, clk_sys on "
          "clk_ref {}, clk_ref "
          "on the ROSC {} at ROSC.DIV {} / CLK_REF_DIV {}, clk_sys / clk_ref x {} kHz = {} kHz",
          r0.degraded,
          Kvasir::Clocks::name(r0.tree),
          Kvasir::Clocks::name(r0.cause),
          r0.failedBoots,
          Kvasir::Clocks::name(Kvasir::Clocks::initResult()),
          sysOnRef(),
          refOnRosc(),
          div,
          refDiv,
          crystalKhz,
          khz);
        judge(r0.degraded && !r0.switchedUp && r0.cause == Result::xoscNotStable
                && r0.tree == Kvasir::Clocks::DegradedTree::ringOscillator
                && r0.failedBoots == failedBoots,
              "the next boot runs degraded on the ring oscillator: DegradedBoot names the crystal "
              "and the boots "
              "before it");
        judge(
          Kvasir::Clocks::initResult() == Result::degraded
            && Kvasir::Clocks::degradedTree() == Kvasir::Clocks::DegradedTree::ringOscillator
            && sysOnRef() && refOnRosc() && near(khz, crystalKhz),
          "the tree: clk_sys on clk_ref on the ROSC, clk_usb on the ROSC (initResult degraded)");
        // the ROSC's ceiling / (ROSC.DIV x CLK_REF_DIV) <= the crystal: a tick of the crystal's CYCLES lasts >= 1 us
        judge(std::uint64_t{refDiv} * div * HW::crystalSpeed
                  >= Kvasir::Rp::ChipTraits::roscBaseHzCeiling
                && timerTickCycles() == HW::crystalSpeed / 1'000'000,
              "clk_ref on the ROSC at most at the crystal's frequency: the TIMER's tick slow, "
              "never fast");

        // 6. the main loop's tries fail while the crystal stays off
        auto const s     = Saboteur::breakCrystal();
        bool const tried = loopUntil([] { return Degraded::report().tries >= 2; },
                                     10s);   // the TIMER runs slow on the ROSC
        Saboteur::stop(s);
        auto const r1 = Degraded::report();
        UC_LOG_I(
          "CLKINIT|crystal kept off: {} tries, the last {}, still degraded: {}, USB configured {}",
          r1.tries,
          Kvasir::Clocks::name(r1.lastTry),
          r1.degraded,
          Usb::isConfigured());
        judge(tried && r1.degraded && r1.lastTry == Result::xoscNotStable,
              "while the crystal stays off every try fails and the boot stays degraded");

        // 7. let it start: the next try switches the tree up
#ifdef KVASIR_CHIP_RP2350
        auto const modeDegraded = readMode();
#endif
        bool const          up = loopUntil([] { return Degraded::report().switchedUp; }, 15s);
        auto const          r2 = Degraded::report();
        auto const          f  = Fc::measure(Kvasir::Clocks::Source::clkSys).khz;
        std::uint32_t const breakWord = Kvasir::Register::readWhole(WD::SCRATCH0::FULLREGISTER);
        UC_LOG_I("CLKINIT|switched up: {} after {} tries; initResult {}, clk_sys {} kHz",
                 r2.switchedUp,
                 r2.tries,
                 Kvasir::Clocks::name(Kvasir::Clocks::initResult()),
                 f);
        judge(up && r2.switchedUp && !r2.degraded && r2.lastTry == Result::ok
                && Kvasir::Clocks::initResult() == Result::ok && !Kvasir::Clocks::degraded()
                && near(f, wantKhz) && (breakWord & bootsMask) == 0,
              "the crystal starts: the main loop switches the tree up, full speed, initResult ok");
#ifdef KVASIR_CHIP_RP2350
        auto const modeUp = readMode();
        UC_LOG_I(
          "CLKINIT|flash read mode: degraded RFMT {:#x} RCMD {:#x} TIMING {:#x}, switched up RFMT "
          "{:#x} RCMD {:#x} "
          "TIMING {:#x}",
          modeDegraded.rfmt,
          modeDegraded.rcmd,
          modeDegraded.timing,
          modeUp.rfmt,
          modeUp.rcmd,
          modeUp.timing);
        judge(modeDegraded.sameBut(modeUp),
              "the degraded boot set the flash's read mode up: the switch-up changed CLKDIV only");
#endif
        judgeReattach("the ring oscillator");

        // 8. PLL_SYS alone, at the next boot: no boot finished its init since the crystal's failures, so that boot runs
        //    degraded at once - on the crystal. One reboot, into a boot that runs: a short stay-away
        UC_LOG_I(
          "CLKINIT|STEP|the next boot breaks PLL_SYS alone: it runs degraded at once, on the "
          "crystal");
        auto const until = Clock::now() + 50ms;
        while(Clock::now() < until) {}
        tour.next   = 2;
        tour.expect = Tour::expectValue;
        Kvasir::Register::writeWhole(WD::SCRATCH0::FULLREGISTER, pllMagic | 1U);
        (void)Kvasir::AnnouncedReset::announce(5'000);
        Kvasir::Chip::reboot();
    }

    // series 2: the boot whose init broke PLL_SYS alone
    // 9. degraded at once (no panic record: the count of the crystal's boots still stands), on the crystal
    auto const r0 = Degraded::report();
    UC_LOG_I(
      "CLKINIT|previous boot: panic record {}; degraded {}, on {}, cause {}, after {} failed boots",
      last.has_value(),
      r0.degraded,
      Kvasir::Clocks::name(r0.tree),
      Kvasir::Clocks::name(r0.cause),
      r0.failedBoots);
    judge(!last && r0.degraded && r0.cause == Result::pllSysNotLocked
            && r0.tree == Kvasir::Clocks::DegradedTree::crystal && r0.failedBoots == failedBoots,
          "a boot whose init fails after a switch-up runs degraded at once: PLL_SYS did not lock, "
          "on the crystal");

    // 10. the tree: clk_ref on the crystal undivided, clk_sys on clk_ref, the TIMER's tick the crystal's MHz of it
    auto const          khz    = Fc::measure(Kvasir::Clocks::Source::clkSys).khz;
    std::uint32_t const refDiv = get<0>(apply(read(Clk::CLK_REF_DIV::_int)));
    UC_LOG_I(
      "CLKINIT|degraded on the crystal: initResult {}, clk_ref on the XOSC {} / CLK_REF_DIV {}, "
      "clk_sys on clk_ref "
      "{}, {} kHz, TIMER tick {} cycles",
      Kvasir::Clocks::name(Kvasir::Clocks::initResult()),
      refOnXosc(),
      refDiv,
      sysOnRef(),
      khz,
      timerTickCycles());
    judge(Kvasir::Clocks::initResult() == Result::degraded
            && Kvasir::Clocks::degradedTree() == Kvasir::Clocks::DegradedTree::crystal
            && refOnXosc() && refDiv == 1 && sysOnRef() && near(khz, crystalKhz)
            && timerTickCycles() == HW::crystalSpeed / 1'000'000,
          "the tree: clk_ref and clk_sys on the crystal, the TIMER and the watchdog ticking exact "
          "microseconds");

    // 11. the tries fail while PLL_SYS stays down (clk_sys runs from clk_ref: the saboteur leaves the tree as it is)
    auto const s     = Saboteur::breakPllSys();
    bool const tried = loopUntil([] { return Degraded::report().tries >= 2; }, 10s);
    Saboteur::stop(s);
    auto const r1 = Degraded::report();
    UC_LOG_I(
      "CLKINIT|PLL_SYS kept down: {} tries, the last {}, still degraded: {}, still on the crystal "
      "{}",
      r1.tries,
      Kvasir::Clocks::name(r1.lastTry),
      r1.degraded,
      refOnXosc() && sysOnRef());
    judge(tried && r1.degraded && r1.lastTry == Result::pllSysNotLocked && refOnXosc()
            && sysOnRef(),
          "while PLL_SYS stays down every try fails and the boot stays on the crystal");

    // 12. let it lock: the next try switches up
    bool const          up        = loopUntil([] { return Degraded::report().switchedUp; }, 15s);
    auto const          r2        = Degraded::report();
    auto const          f         = Fc::measure(Kvasir::Clocks::Source::clkSys).khz;
    std::uint32_t const breakWord = Kvasir::Register::readWhole(WD::SCRATCH0::FULLREGISTER);
    UC_LOG_I("CLKINIT|switched up: {} after {} tries; initResult {}, clk_sys {} kHz",
             r2.switchedUp,
             r2.tries,
             Kvasir::Clocks::name(Kvasir::Clocks::initResult()),
             f);
    judge(up && r2.switchedUp && !r2.degraded && r2.lastTry == Result::ok
            && Kvasir::Clocks::initResult() == Result::ok && near(f, wantKhz)
            && (breakWord & bootsMask) == 0,
          "PLL_SYS locks: the main loop switches up from the crystal, full speed, initResult ok");
    judgeReattach("the crystal");
    UC_LOG_I("CLKINIT|DONE|ok={}|fail={}", tour.ok, tour.fail);

    HW::Every<HW::SystickClock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::run<
          Kvasir::Hook::MainLoop>();   // StackProtector, DegradedBoot::turn(), the USB device
    }
}

template struct Kvasir::Startup::Start<Startup>;
