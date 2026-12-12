// 202_rom_reboot_other_core: the boot ROM's reboots in an image that runs code on both cores (chip/rp_common
// BootromReboot.hpp). A reboot masks the calling core's interrupts (201_rom_reboot_masked) and stops the other core -
// Port::StopOtherCore, the fatal path's step: core 0 resets core 1 into the boot ROM, core 1 parks core 0 in its NMI -
// so no handler on either core feeds the watchdog while the boot ROM waits for it. Each boot puts a health supervisor
// on one core (1 ms tick) and reboots from the other: twelve reboots, the four pairs of calling core and NORMAL /
// FLASH_UPDATE three times each (RP2040: NORMAL only). Judges itself: ROMCORE|DONE|ok=..|fail=..
//
// What it shows
//   - Bootrom::reboot() / rebootFlashUpdate() on core 0 while core 1's SysTick runs the supervisor: core 1 is reset
//     before the ROM call. Without it, core 1's turn inside the boot ROM's millisecond feeds the watchdog, core 0's
//     loop, parked in the ROM, starves, and the supervisor's panic on core 1 reboots NORMAL (201's failure)
//   - the same on core 1 while core 0's TIMER alarm runs the supervisor: core 0 is parked in its NMI. Without it the
//     reboot never comes: core 0's loop still beats, so nothing starves, and the supervisor feeds the watchdog for good
//     while core 1 waits in the boot ROM. Core 0 notices after `core1RebootBound` and reboots itself
//   - RP2350: the supervisor's tick counts its turns inside the boot ROM's countdown (Watchdog::remainingTicks(), as in
//     201); Bootrom::bootInfo().bootType names the reboot the boot ROM saw
//   - a Health::Supervisor serviced from either core: one tick per core, only the chosen one calls service()
#include "Board.hpp"

#include <chip/rp_common/flash.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

// a starved check panics, and the panic's reboot is Bootrom::reboot(): a product's supervisor
template<>
struct Kvasir::Health::StarvationReaction<Kvasir::Tag::User> {
    using type = Kvasir::Health::OnStarvation::Panic;
};

// TIMER0: one counter for the chip, readable from both cores
using Clock = HW::TimerClock;

struct LoopHealth {   // core 0's main loop, one beat a turn
    static constexpr std::string_view name = "loop";
    // above announce()'s wait for the printer (at most 500 ms), in which the loop does not turn
    static constexpr auto maxInterval = 1000ms;
};

namespace Ticks {
void onCore0Alarm();
void onCore1Tick();
}   // namespace Ticks

// core 0's supervisor tick: a TIMER0 alarm
using Core0Alarm = Kvasir::Timer::Alarm<Clock, 0, &Ticks::onCore0Alarm>;

// core 1's: its own SysTick every 1 ms on the core clock (TIMER0 belongs to core 0's list; 166's tick)
struct Core1Tick {
    using Regs = Kvasir::Peripheral::SYSTICK::Registers<>;

    static constexpr std::uint32_t reload
      = static_cast<std::uint32_t>(HW::clockSpeedValue / 1000) - 1U;

    static constexpr auto initStepPeripheryConfig
      = list(write(Regs::CSR::ENABLEValC::counter_is_disabled),
             write(Regs::CSR::CLKSOURCEValC::processor),
             write(Regs::RVR::reload, Kvasir::Register::value<reload>()),
             write(Regs::CVR::current, Kvasir::Register::value<0>()));

    static constexpr auto initStepInterruptConfig
      = list(Kvasir::Nvic::makeSetPriority<2>(Kvasir::Interrupt::systick),
             Kvasir::Nvic::makeClearPending(Kvasir::Interrupt::systick));

    static constexpr auto initStepPeripheryEnable
      = list(write(Regs::CSR::TICKINTValC::interrupt_enabled),
             write(Regs::CSR::ENABLEValC::counter_is_operating),
             Kvasir::Nvic::makeEnable(Kvasir::Interrupt::systick));

    using Isr
      = Kvasir::Nvic::Isr<&Ticks::onCore1Tick, std::decay_t<decltype(Kvasir::Interrupt::systick)>>;
};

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

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

[[noreturn]] void core1Main();

using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, 2000>,
                                             Core1FaultHandler,
                                             Core1Tick>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Core0Alarm,
                                         Work,
                                         Core1>;

struct HealthConfig {
    // a turn every 1 ms falls into the boot ROM's 1 ms countdown at almost every reboot (201)
    static constexpr auto period = 1ms;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

namespace {
enum class Kind : std::uint32_t { normal, flashUpdate };

constexpr std::uint32_t reboots = 12;

constexpr auto          healthyRun   = 300ms;
constexpr std::uint32_t minimumTurns = 250;
// core 1's reboot: announce() (at most 500 ms) and the boot ROM's 1 ms, with room
constexpr auto core1RebootBound = 2000ms;

#ifdef KVASIR_CHIP_RP2350
// Bootrom's reboot delay, 1 ms, in the watchdog's microsecond ticks (CTRL.TIME, RP2350 datasheet Table 1359); the
// supervisor reloads 500 ms at every turn
constexpr std::uint32_t romCountdownTicks = 1'000;
#endif

// reboot n: the calling core alternates, the kind changes every second reboot - every pair of core and kind in four
constexpr std::uint32_t callerOf(std::uint32_t n) { return n % 2; }

constexpr Kind kindOf(std::uint32_t n) {
#ifdef KVASIR_CHIP_RP2350
    return (n / 2) % 2 == 0 ? Kind::normal : Kind::flashUpdate;
#else
    (void)n;
    return Kind::normal;
#endif
}

constexpr std::string_view nameOf(Kind k) { return k == Kind::normal ? "normal" : "flash update"; }

struct Tour {
    static constexpr std::uint32_t magicValue  = 0x202B'007AU;
    static constexpr std::uint32_t expectValue = 0x202E'C7EDU;
    std::uint32_t                  magic;
    std::uint32_t                  expect;   // set right before a reboot of the tour
    std::uint32_t                  done;     // reboots so far
    std::uint32_t rebooting;   // set right before the reboot call: the tick counts from here
    std::uint32_t turnsInRomCountdown;
    std::uint32_t ok;
    std::uint32_t fail;
};

[[gnu::section(".noInit")]] Tour volatile tour;

// set by core 0 before either tick runs, unchanged for the boot: which core's tick services the supervisor (2: none)
std::uint32_t volatile supervisorCore = 2;
// the supervisor's turns this boot
std::uint32_t volatile turns = 0;
// core 0 -> core 1: reboot as Kind + 1; core 1 -> core 0: it called the reboot
std::uint32_t volatile core1Request = 0;
std::uint32_t volatile core1Called  = 0;

void judge(bool             good,
           std::uint32_t    n,
           std::uint32_t    caller,
           Kind             kind,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("ROMCORE|CHECK|{}|core {}|{}|{}|{}",
             n,
             caller,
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

// the supervisor's turn, on the core this boot gave it to
void supervisorTurn() {
    turns = turns + 1;
#ifdef KVASIR_CHIP_RP2350
    // the boot ROM armed the watchdog for its millisecond: this turn's feed would undo the reboot
    if(tour.rebooting != 0 && Watchdog::remainingTicks() <= romCountdownTicks) {
        tour.turnsInRomCountdown = tour.turnsInRomCountdown + 1;
    }
#endif
    Health::service();
}
}   // namespace

namespace Ticks {
void onCore0Alarm() {
    supervisorTurn();
    Core0Alarm::arm(Clock::now() + HealthConfig::period);
}

void onCore1Tick() {
    if(supervisorCore == 1) { supervisorTurn(); }
}
}   // namespace Ticks

[[noreturn]] void core1Main() {
    while(true) {
        auto const request = core1Request;
        if(request != 0) {
            core1Request = 0;
            UC_LOG_I("ROMCORE|CORE1|calling the reboot");
            core1Called = 1;
            rebootAs(static_cast<Kind>(request - 1));
        }
    }
}

int main() {
    // a watchdog reset leaves the RP2350's watchdog enabled; nothing may bite before the supervisor runs
    Health::holdOff();
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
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
        auto const n      = tour.done;
        auto const caller = callerOf(n - 1);
        auto const kind   = kindOf(n - 1);
        judge(cause == Kvasir::PM::ResetCause::watchdogTimer
                || cause == Kvasir::PM::ResetCause::watchdogForce,
              n,
              caller,
              kind,
              "the reboot was a watchdog reset");
        judge(!starvation.has_value(),
              n,
              caller,
              kind,
              "no check starved while the boot ROM waited");
#ifdef KVASIR_CHIP_RP2350
        using Kvasir::Bootrom::BootInfo;
        auto const info = Kvasir::Bootrom::bootInfo();
        UC_LOG_I(
          "ROMCORE|SEEN|{}|supervisor turns in the boot ROM's countdown {}|boot type {:#04x}",
          n,
          tour.turnsInRomCountdown,
          info.bootType);
        judge(tour.turnsInRomCountdown == 0,
              n,
              caller,
              kind,
              "no supervisor turn ran in the boot ROM's countdown");
        auto const want = kind == Kind::normal ? BootInfo::typeNormal : BootInfo::typeFlashUpdate;
        judge(info.valid && (info.bootType & ~BootInfo::typeChainedFlag) == want,
              n,
              caller,
              kind,
              "the boot ROM booted the reboot's type");
#endif
    }

    if(tour.done >= reboots) {
        // the supervisor on core 0 from here on
        supervisorCore = 0;
        Core0Alarm::arm(Clock::now() + HealthConfig::period);
        UC_LOG_I("ROMCORE|DONE|ok={}|fail={}", tour.ok, tour.fail);
        idle();
    }

    auto const n      = tour.done + 1;
    auto const caller = callerOf(tour.done);
    auto const kind   = kindOf(tour.done);
    // the supervisor on the other core than the one that reboots; its first turn arms the watchdog
    supervisorCore = caller == 0 ? 1U : 0U;
    if(supervisorCore == 0) { Core0Alarm::arm(Clock::now() + HealthConfig::period); }
    runFor(healthyRun);
    judge(turns >= minimumTurns, n, caller, kind, "the supervisor's tick runs before the reboot");
    UC_LOG_I("ROMCORE|STEP|{}|{} reboot from core {}, supervisor on core {}, {} turns so far",
             n,
             nameOf(kind),
             caller,
             supervisorCore,
             turns);
    tour.done                = n;
    tour.turnsInRomCountdown = 0;
    tour.expect              = Tour::expectValue;
    tour.rebooting           = 1;
    if(caller == 0) { rebootAs(kind); }

    core1Request = static_cast<std::uint32_t>(kind) + 1U;
    runFor(core1RebootBound);
    // still here: core 1's reboot did not come - the supervisor on core 0 kept feeding the watchdog
    judge(false, n, caller, kind, "core 1's reboot came");
#ifdef KVASIR_CHIP_RP2350
    judge(tour.turnsInRomCountdown == 0,
          n,
          caller,
          kind,
          "no supervisor turn ran in the boot ROM's countdown");
#endif
    UC_LOG_I("ROMCORE|STEP|{}|core 1 {} the reboot; core 0 reboots instead",
             n,
             std::string_view{core1Called != 0 ? "called" : "never called"});
    tour.turnsInRomCountdown = 0;
    rebootAs(kind);
}

template struct Kvasir::Startup::Start<Startup>;
