// 201_rom_reboot_masked: the boot ROM's reboots with a health supervisor in a timer interrupt (chip/rp_common
// BootromReboot.hpp). The RP2350 boot ROM's reboot() arms the watchdog for 1 ms and waits for it in a WFI loop.
// Bootrom::reboot() and rebootFlashUpdate() mask interrupts before the call, so the supervisor's next turn cannot feed the
// watchdog in that millisecond. A tour of ten reboots, NORMAL and FLASH_UPDATE in turn (RP2040: ten plain reboots); each
// boot judges the one before. Judges itself: ROMREBOOT|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Bootrom::reboot() and, on the RP2350, rebootFlashUpdate(windowBase) under a supervisor that feeds the
//     watchdog from a 1 ms TIMER alarm: the reset comes when the boot ROM set it, whatever the alarm does meanwhile
//   - what a supervisor turn inside the boot ROM's millisecond did before the mask: its feed reloads the watchdog, the
//     main loop, parked in the ROM, starves its check, and the supervisor's Panic reboots again through
//     Bootrom::reboot() - a NORMAL reboot, which replaces the FLASH_UPDATE request in the watchdog's scratch registers.
//     The next boot then finds a starvation record, a supervisor turn counted inside the countdown and the wrong boot
//     type (README: the run on the library without the mask)
//   - RP2350: Watchdog::remainingTicks() (CTRL.TIME) read in the alarm tells the boot ROM's countdown (1 ms) from the
//     supervisor's own (500 ms); Bootrom::bootInfo().bootType names the reboot the boot ROM saw
//   - Health::StarvationReaction = OnStarvation::Panic: a starved check panics, and the panic reboots
#include "Board.hpp"

#include <chip/rp_common/flash.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

// a starved check panics, and the panic's reboot is Bootrom::reboot(): a product's supervisor
template<>
struct Kvasir::Health::StarvationReaction<Kvasir::Tag::User> {
    using type = Kvasir::Health::OnStarvation::Panic;
};

// TIMER0: the alarm's clock, readable from the interrupt and the loop alike
using Clock = HW::TimerClock;

struct LoopHealth {   // the main loop, one beat a turn
    static constexpr std::string_view name = "loop";
    // above announce()'s wait for the printer (at most 500 ms), in which the loop does not turn
    static constexpr auto maxInterval = 1000ms;
};

namespace Alarms { void onTick(); }   // namespace Alarms

using TickAlarm = Kvasir::Timer::Alarm<Clock, 0, &Alarms::onTick>;

struct Work {
    static void turn() { Kvasir::Health::checkIn<LoopHealth>(); }

    using Extends = brigand::list<Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &turn>,
                                  Kvasir::Health::Check<LoopHealth>>;
};

struct WatchdogConfig {
    static constexpr auto clockSpeed  = HW::crystalSpeed;
    static constexpr auto overrunTime = std::chrono::milliseconds{500};
    static constexpr bool pauseOnDebug
      = false;   // the printer reads over SWD all the time (89's note)
    static constexpr bool gatedFeed = true;
};

using Watchdog = Kvasir::Watchdog<WatchdogConfig>;

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::Watchdog;
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         HW::SystickClock,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         TickAlarm,
                                         Work>;

struct HealthConfig {
    // The boot ROM's countdown is 1 ms: a turn every 1 ms falls into it at almost every reboot, a 10 ms one at about one
    // in ten.
    static constexpr auto period = 1ms;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

namespace {
enum class Kind : std::uint32_t { normal, flashUpdate };

constexpr std::uint32_t reboots = 10;

// the supervisor turns a healthy run must see at least (300 ms at one turn a millisecond)
constexpr auto          healthyRun   = 300ms;
constexpr std::uint32_t minimumTurns = 250;

#ifdef KVASIR_CHIP_RP2350
// Bootrom's reboot delay, 1 ms, in the watchdog's ticks: CTRL.TIME counts microseconds (RP2350 datasheet Table 1359).
// The supervisor reloads 500 ms at every turn, so a count this low is the boot ROM's.
constexpr std::uint32_t romCountdownTicks = 1'000;
#endif

// RP2350: NORMAL and FLASH_UPDATE in turn. The RP2040 has no FLASH_UPDATE, and its Bootrom::reboot() is the watchdog's
// immediate trigger.
constexpr Kind kindOf(std::uint32_t n) {
#ifdef KVASIR_CHIP_RP2350
    return n % 2 == 0 ? Kind::normal : Kind::flashUpdate;
#else
    (void)n;
    return Kind::normal;
#endif
}

constexpr std::string_view nameOf(Kind k) { return k == Kind::normal ? "normal" : "flash update"; }

struct Tour {
    static constexpr std::uint32_t magicValue  = 0x201B'007AU;
    static constexpr std::uint32_t expectValue = 0x201E'C7EDU;
    std::uint32_t                  magic;
    std::uint32_t                  expect;   // set right before a reboot of the tour
    std::uint32_t                  done;     // reboots so far
    std::uint32_t rebooting;   // set right before the reboot call: the alarm counts from here
    std::uint32_t turnsInRomCountdown;
    std::uint32_t ok;
    std::uint32_t fail;
};

[[gnu::section(".noInit")]] Tour volatile tour;

// the supervisor's turns this boot, counted by the alarm
std::uint32_t volatile turns = 0;

void judge(bool             good,
           std::uint32_t    n,
           Kind             kind,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("ROMREBOOT|CHECK|{}|{}|{}|{}",
             n,
             nameOf(kind),
             what,
             std::string_view{good ? "ok" : "FAIL"});
}

void runFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

[[noreturn]] void idle() {
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

[[noreturn]] void rebootAs(Kind kind) {
#ifdef KVASIR_CHIP_RP2350
    if(kind == Kind::flashUpdate) {
        // the image's own first byte: a board without a partition table boots this image again
        Kvasir::Bootrom::rebootFlashUpdate(Kvasir::Flash::xipBase);
    }
#else
    (void)kind;
#endif
    Kvasir::Bootrom::reboot();
}
}   // namespace

namespace Alarms {
// the supervisor's turn: an interrupt, so it runs while main waits in the boot ROM - unless the reboot masked it
void onTick() {
    turns = turns + 1;
#ifdef KVASIR_CHIP_RP2350
    // the boot ROM armed the watchdog for its millisecond: this turn's feed would undo the reboot
    if(tour.rebooting != 0 && Watchdog::remainingTicks() <= romCountdownTicks) {
        tour.turnsInRomCountdown = tour.turnsInRomCountdown + 1;
    }
#endif
    Health::service();
    TickAlarm::arm(Clock::now() + HealthConfig::period);
}
}   // namespace Alarms

int main() {
    // a watchdog reset leaves the RP2350's watchdog enabled; nothing may bite before the supervisor runs
    Health::holdOff();
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main;
    // the starvation record before logReport() takes it
    auto const starvation = Kvasir::Health::lastStarvation.load();
    Health::logReport();
    bool const tourBoot = tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    tour.rebooting      = 0;
    // this boot reboots again, announced: the printer must be back from the last one first
    (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);

    if(!tourBoot) {
        tour.magic = Tour::magicValue;
        tour.done  = 0;
        tour.ok    = 0;
        tour.fail  = 0;
    } else {
        auto const n    = tour.done;
        auto const kind = kindOf(n - 1);
        judge(cause == Kvasir::PM::ResetCause::watchdogTimer
                || cause == Kvasir::PM::ResetCause::watchdogForce,
              n,
              kind,
              "the reboot was a watchdog reset");
        judge(!starvation.has_value(), n, kind, "no check starved while the boot ROM waited");
#ifdef KVASIR_CHIP_RP2350
        using Kvasir::Bootrom::BootInfo;
        auto const info = Kvasir::Bootrom::bootInfo();
        UC_LOG_I(
          "ROMREBOOT|SEEN|{}|supervisor turns in the boot ROM's countdown {}|boot type {:#04x}",
          n,
          tour.turnsInRomCountdown,
          info.bootType);
        judge(tour.turnsInRomCountdown == 0,
              n,
              kind,
              "no supervisor turn ran in the boot ROM's countdown");
        auto const want = kind == Kind::normal ? BootInfo::typeNormal : BootInfo::typeFlashUpdate;
        judge(info.valid && (info.bootType & ~BootInfo::typeChainedFlag) == want,
              n,
              kind,
              "the boot ROM booted the reboot's type");
#endif
    }

    // the supervisor's first turn (in the interrupt) arms the watchdog
    TickAlarm::arm(Clock::now() + HealthConfig::period);
    runFor(healthyRun);

    if(tour.done >= reboots) {
        UC_LOG_I("ROMREBOOT|DONE|ok={}|fail={}", tour.ok, tour.fail);
        idle();
    }

    auto const n    = tour.done + 1;
    auto const kind = kindOf(tour.done);
    judge(turns >= minimumTurns, n, kind, "the supervisor's alarm runs before the reboot");
    UC_LOG_I("ROMREBOOT|STEP|{}|{} reboot, {} supervisor turns so far", n, nameOf(kind), turns);
    tour.done                = n;
    tour.turnsInRomCountdown = 0;
    tour.expect              = Tour::expectValue;
    tour.rebooting           = 1;
    rebootAs(kind);
}

template struct Kvasir::Startup::Start<Startup>;
