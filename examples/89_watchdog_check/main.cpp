// 89_watchdog_check: the watchdog checked against the data sheet, on the chip, across the resets
// it makes. A tour over boots (like 80_panic_reboot): each boot judges what the step before it set
// off, then sets off the next. One `WATCHDOG|CHECK|name|measured|expected|ok/FAIL` line per check,
// `WATCHDOG|DONE|ok=..|failed=..` at the end.
//
// What it shows
//   - Kvasir::Watchdog<Config> (chip/rp_common/watchdog.hpp): timeout, tick and LOAD computed at
//     compile time (static_asserts below pin the numbers, the RP2040's erratum E1 included),
//     arm() / disarm() / feed() / trigger() / remainingTicks() / causedReset() at run time
//   - the timeout measured from the last feed to the reset: the old run writes the TIMER's time
//     since the feed into SCRATCH0 in a tight loop until the reset cuts it off. The TIMER itself is
//     reset with everything else, the scratch registers are not (RP2350 datasheet 12.9.5 md
//     l.63998, RP2040 4.7.4 md l.30104) - so a word written BEFORE the reset is the timeout, to a
//     microsecond, and no clock has to survive the reset. SCRATCH0 is the one word no SDK path
//     writes (chip_rp_common WatchdogBoot.hpp's owner table: SCRATCH1 the chip-reset mark every
//     boot's first step writes, SCRATCH3 the RP2040's core reset guard, SCRATCH2/3 the RP2350 boot
//     ROM reboot's p0/p1 - RP2350 5.4.8.24 md l.22810 -, SCRATCH4..7 the watchdog boot vector).
//     The SCRATCH2/3 pattern below is 89's own on the RP2040 too: there SCRATCH3 is the core reset
//     guard's word, which this single-core image does not arm (only a multicore flash image does)
//   - REASON (timer / force) and PM::resetCause() after a timeout, a CTRL.TRIGGER and a
//     Kvasir::Bootrom::reboot(); the scratch registers through each; and that a watchdog the
//     reboot left ENABLED (the RP2350's boot ROM reboot, any timeout) is off again in main:
//     FirstInitStep stops it
//   - RP2350: the step before every reset of ours (the one reset owner, rp_common WatchdogReset.hpp) - POWMAN forced
//     onto the LPOSC and the wait for SEQ_CFG.USING_FAST_POWCK = 0 (bounded, 1 ms), run in a boot without the reset;
//     after a CTRL.TRIGGER and a boot ROM reboot: the bit released, POWMAN on clk_ref, the AON timer at 1 kHz
//   - pause on debug, checked from outside: write 1 into `request` and the firmware arms a 1 s
//     watchdog and stops feeding; halt the core for a few seconds with the probe and the reset
//     still comes 1 s of RUN time after the arm (README "Pause on debug")
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <string_view>
#include <type_traits>

#ifndef KVASIR_CHIP_RP2040
    #include <chip/WatchdogDomains.hpp>
    #include <chip/rp_common/Powman.hpp>
    #include <peripherals/POWMAN.hpp>
    #include <peripherals/SYSCFG.hpp>
#endif
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
constexpr bool rp2040 = Kvasir::Chip::part == Kvasir::Chip::Part::rp2040;

// The checks run with pauseOnDebug = false: a log printer reads RTT over SWD all the time, and
// PAUSE_JTAG would stop the counter for each of its accesses. Only the pause check (and the info
// step after the tour) keep the reset value, true.
template<std::int64_t OverrunUs, bool Pause = false>
struct WatchdogConfig {
    static constexpr auto clockSpeed   = HW::crystalSpeed;   // clk_ref, which the tick divides
    static constexpr auto overrunTime  = std::chrono::microseconds{OverrunUs};
    static constexpr bool pauseOnDebug = Pause;
};

using W50ms  = Kvasir::Watchdog<WatchdogConfig<50'000>>;
using W200ms = Kvasir::Watchdog<WatchdogConfig<200'000>>;
using W1s    = Kvasir::Watchdog<WatchdogConfig<1'000'000>>;
// The longest timeout with a 1 us tick: LOAD = 0xffffff (RP2350 Table 1360), on the RP2040 half of
// it, since E1 makes the counter go down by two per tick (RP2040 Table 568).
using WMaxMicro = Kvasir::Watchdog<WatchdogConfig<rp2040 ? 8'388'607 : 16'777'215>>;
// Past that the RP2350 divides the tick further (15 cycles = 1.25 us at 12 MHz); the RP2040
// cannot, its tick is the TIMER's. (On the RP2040 this names W1s and the step is skipped.)
using WCoarse = std::conditional_t<rp2040, W1s, Kvasir::Watchdog<WatchdogConfig<20'000'000>>>;
using WPause  = Kvasir::Watchdog<WatchdogConfig<1'000'000, true>>;

// What the driver computes, pinned (12 MHz crystal on every board here).
static_assert(HW::crystalSpeed == 12'000'000,
              "the numbers below assume a 12 MHz clk_ref");
static_assert(W1s::cyclesPerTick == 12 && W1s::ticks == 1'000'000);
static_assert(W1s::reloadValue == (rp2040 ? 2'000'000 : 1'000'000),
              "RP2040-E1: LOAD is doubled");
static_assert(W50ms::timeout == 50ms && W200ms::timeout == 200ms && W1s::timeout == 1s);
static_assert(WMaxMicro::reloadValue == (rp2040 ? 0xFFFFFEU : 0xFFFFFFU));
static_assert(rp2040 || (WCoarse::cyclesPerTick == 15 && WCoarse::ticks == 16'000'000));
static_assert(rp2040 || WCoarse::timeout == 20s);
#ifndef KVASIR_CHIP_RP2040
// The longest the driver allows on the RP2350: the 9-bit tick divider at 511 (Table 663) and a
// full LOAD, 511 * 0xffffff / 12 MHz = 714.4 s. 715 s does not compile.
static_assert(Kvasir::Watchdog<WatchdogConfig<714'000'000>>::cyclesPerTick == 511);
#endif

using WD        = Kvasir::Peripheral::WATCHDOG::Registers<>;
using TimerRegs = Kvasir::Peripheral::TIMER::Registers<0>;

std::uint32_t timerLow() { return get<0>(apply(read(TimerRegs::TIMERAWL::FULLREGISTER))); }

std::uint32_t ctrlRaw() { return get<0>(apply(read(WD::CTRL::FULLREGISTER))); }

std::uint32_t timeRaw() { return get<0>(apply(read(WD::CTRL::time))); }

std::array<std::uint32_t,
           8>
scratch() {
    auto const r = apply(read(WD::SCRATCH0::FULLREGISTER),
                         read(WD::SCRATCH1::FULLREGISTER),
                         read(WD::SCRATCH2::FULLREGISTER),
                         read(WD::SCRATCH3::FULLREGISTER),
                         read(WD::SCRATCH4::FULLREGISTER),
                         read(WD::SCRATCH5::FULLREGISTER),
                         read(WD::SCRATCH6::FULLREGISTER),
                         read(WD::SCRATCH7::FULLREGISTER));
    return {get<0>(r), get<1>(r), get<2>(r), get<3>(r), get<4>(r), get<5>(r), get<6>(r), get<7>(r)};
}

// SCRATCH2/3 carry a pattern through each reset (SCRATCH4..7 are the boot ROM's watchdog boot
// vector, RP2350 5.2.4 / RP2040 2.8.1.1: not written here except SCRATCH4 in the reboot step).
constexpr std::uint32_t pattern(std::uint32_t step) { return 0x5CA7'C000U | step; }

void writePatterns(std::uint32_t step) {
    apply(write(WD::SCRATCH2::FULLREGISTER, pattern(step)),
          write(WD::SCRATCH3::FULLREGISTER, ~pattern(step)));
}

#ifndef KVASIR_CHIP_RP2040
using AonTimer = Kvasir::Powman::AonTimer<HW::crystalSpeed>;

std::uint32_t aonLow() { return static_cast<std::uint32_t>(AonTimer::raw()); }

// The step before every watchdog reset Kvasir makes (chip/WatchdogDomains.hpp beforeReset, through the one reset
// owner rp_common/WatchdogReset.hpp): SYSCFG.AUXCTRL bit 0 forces POWMAN onto the LPOSC (RP2350 datasheet Table 1435
// md l.67304), and POWMAN SEQ_CFG.USING_FAST_POWCK reads 0 once it runs there (Table 523 md l.26186) - waited for,
// bounded at 1 ms (Chip::PowmanLposcBound). Run here without the reset: the wait's result and time, then the bit
// released and the clock back.
using SeqCfg  = Kvasir::Peripheral::POWMAN::Registers<>::SEQ_CFG;
using AuxCtrl = Kvasir::Peripheral::SYSCFG::Registers<>::AUXCTRL;

std::uint32_t fastPowck() { return get<0>(apply(read(SeqCfg::using_fast_powck))); }

void checkRange(std::string_view,
                std::int64_t,
                std::int64_t,
                std::int64_t,
                std::string_view);
void checkEq(std::string_view,
             std::uint32_t,
             std::uint32_t);

void powmanLposcCheck() {
    checkEq("powman_fast_before", fastPowck(), 1U);
    auto const t0       = timerLow();
    bool const switched = Kvasir::Rp::WatchdogDomains::forcePowmanOnLposc();
    auto const dt       = timerLow() - t0;
    auto const onLposc  = fastPowck();
    Kvasir::Rp::WatchdogDomains::releasePowmanLposc();
    auto const t1 = timerLow();
    while(fastPowck() == 0U && timerLow() - t1 < 10'000U) {}
    auto const back = timerLow() - t1;
    UC_LOG_I(
      "WATCHDOG|INFO|powman onto the LPOSC: switched {} after {} us, back on clk_ref after {} us",
      switched,
      dt,
      back);
    checkEq("powman_lposc_switched", switched ? 1U : 0U, 1U);
    checkEq("powman_lposc_using_fast_powck", onLposc, 0U);
    checkRange("powman_lposc_wait_time", dt, 0, 1'000, "us");
    checkEq("powman_released_fast_again", fastPowck(), 1U);
}

// After a reset of ours (both paths force POWMAN onto the LPOSC first): the next boot released the bit (clock_config.hpp
// vregInit), POWMAN is back on clk_ref, and the AON timer ticks at 1 kHz again - a bit left set ran it at ~2.7 Hz.
void judgePowman() {
    checkEq("powman_auxctrl_released", get<0>(apply(read(AuxCtrl::auxctrl))) & 1U, 0U);
    checkEq("powman_fast_after_reset", fastPowck(), 1U);
    auto const a0 = aonLow();
    auto const t0 = timerLow();
    while(timerLow() - t0 < 100'000U) {}
    checkRange("aon_ms_in_100ms_after_reset",
               static_cast<std::int64_t>(aonLow() - a0),
               99,
               101,
               "ms");
}
#else
std::uint32_t aonLow() { return 0; }

void powmanLposcCheck() {}

void judgePowman() {}
#endif

enum class Kind : std::uint8_t { rate, feed, powman, trigger, bootromReboot, timeout, info };

struct Step {
    Kind             kind;
    std::string_view what;
    std::uint32_t    timeout;   // index into Timeouts for rate / timeout / info
    bool             available;
};

struct TimeoutInfo {
    std::int64_t timeoutNs;
    std::int64_t tickNs;
};

template<typename W>
constexpr TimeoutInfo infoOf() {
    return {W::timeout.count(), W::tickPeriod.count()};
}

constexpr std::array timeouts{infoOf<W50ms>(),
                              infoOf<W200ms>(),
                              infoOf<W1s>(),
                              infoOf<WMaxMicro>(),
                              infoOf<WCoarse>(),
                              infoOf<WPause>()};

constexpr std::array steps{
  Step{         Kind::rate,             "rate_1us_tick", 2, !rp2040},
  Step{         Kind::rate,          "rate_coarse_tick", 4, !rp2040},
  Step{         Kind::feed,             "fed_10x_200ms", 1,    true},
  Step{       Kind::powman,         "powman_lposc_wait", 0, !rp2040},
  Step{      Kind::trigger,              "ctrl_trigger", 0,    true},
  Step{Kind::bootromReboot,            "bootrom_reboot", 0,    true},
  Step{      Kind::timeout,              "timeout_50ms", 0,    true},
  Step{      Kind::timeout,             "timeout_200ms", 1,    true},
  Step{      Kind::timeout,                "timeout_1s", 2,    true},
  Step{      Kind::timeout,      "timeout_max_1us_tick", 3,    true},
  Step{      Kind::timeout,        "timeout_20s_coarse", 4, !rp2040},
  Step{         Kind::info, "timeout_1s_pause_on_debug", 5, !rp2040},
};

struct Tour {
    static constexpr std::uint32_t magicValue  = 0x3D06'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED0U;   // a reset of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  next;     // the step the next boot judges is next - 1
    std::uint32_t                  expect;   // Expect while a deliberate reset is pending
    std::uint32_t                  pause;    // 1: the reset pending is the pause check's
    std::uint32_t                  ok;
    std::uint32_t                  failed;
    std::uint32_t                  aonStart;   // RP2350: the AON timer (ms) at the pause arm
    std::uint32_t                  aonLast;    // ... and its last reading before the reset
    std::uint32_t                  printerWasListening;   // at the last deliberate reset
    // The first failures, named in the DONE line: a boot that resets within the printer's 1.5 s
    // away (an announced reset) leaves no log at all. The name is a string in flash, valid in
    // every boot of the same image.
    static constexpr std::size_t kept = 4;
    std::uint32_t                failStep[kept];
    char const*                  failName[kept];
    std::int64_t                 failMeasured[kept];
};

// volatile: uninitialised and read back after a reset (LTO would narrow it otherwise)
[[gnu::section(".noInit")]] Tour volatile tour;

// Written from outside (the printer's control socket, or JLinkExe): 1 = the pause check.
[[gnu::used]] std::uint32_t volatile request{};

// The step whose checks run now: the step judged after its reset, or the in-boot step.
std::uint32_t checkingStep = 0xFF;

void tally(bool             ok,
           std::string_view name,
           std::int64_t     measured) {
    if(ok) {
        tour.ok = tour.ok + 1;
        return;
    }
    if(tour.failed < Tour::kept) {
        auto const i         = tour.failed;
        tour.failStep[i]     = checkingStep;
        tour.failName[i]     = name.data();   // a NUL-terminated literal
        tour.failMeasured[i] = measured;
    }
    tour.failed = tour.failed + 1;
}

void checkRange(std::string_view name,
                std::int64_t     measured,
                std::int64_t     lo,
                std::int64_t     hi,
                std::string_view unit) {
    bool const ok = lo <= measured && measured <= hi;
    tally(ok, name, measured);
    if(ok) {
        UC_LOG_I("WATCHDOG|CHECK|{}|{}{}|{}..{}{}|ok", name, measured, unit, lo, hi, unit);
    } else {
        UC_LOG_E("WATCHDOG|CHECK|{}|{}{}|{}..{}{}|FAIL", name, measured, unit, lo, hi, unit);
    }
}

void checkEq(std::string_view name,
             std::uint32_t    measured,
             std::uint32_t    expected) {
    bool const ok = measured == expected;
    tally(ok, name, measured);
    if(ok) {
        UC_LOG_I("WATCHDOG|CHECK|{}|{:#x}|{:#x}|ok", name, measured, expected);
    } else {
        UC_LOG_E("WATCHDOG|CHECK|{}|{:#x}|{:#x}|FAIL", name, measured, expected);
    }
}

// Lets the line before it leave, then (with a printer listening) gets the probe off the chip
// before the reset (Kvasir_SDK Runtime/AnnouncedReset.hpp). A watchdog left to run out resets later
// than the printer's default 1.5 s away: `stayAway` covers it, or the RP2040 reset under a
// reconnected printer ends in the Rescue DP.
void beforeReset(std::chrono::milliseconds stayAway = {}) {
    auto const until = Clock::now() + 50ms;
    while(Clock::now() < until) {}
    tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
    (void)Kvasir::AnnouncedReset::announce(stayAway);
}

// The boot after a reset a printer was told of: the printer is away for its pause, then
// reconnects. The next step's reset must not fall into that reconnect (on the RP2040 the DLL then
// "rescues" the chip), so wait until it listens again - or ~3 s, if it went for good.
void awaitPrinterIfOneWasThere() {
    if(tour.printerWasListening == 1U) { (void)Kvasir::AnnouncedReset::waitForPrinter(3s); }
}

// Arm, feed once, note the time, then write the time since the feed into SCRATCH0 until the reset
// cuts it off (SCRATCH1 is the SDK's: every boot's first step overwrites it with the chip-reset mark).
template<typename W>
[[noreturn]] void armAndStarve(bool sampleAon) {
    W::arm();
    W::feed();
    auto const t0 = timerLow();
    apply(write(WD::SCRATCH0::FULLREGISTER, Kvasir::Register::value<0>()));
    if(sampleAon) {
        tour.aonStart = aonLow();
        while(true) {
            apply(write(WD::SCRATCH0::FULLREGISTER, timerLow() - t0));
            tour.aonLast = aonLow();
        }
    }
    while(true) { apply(write(WD::SCRATCH0::FULLREGISTER, timerLow() - t0)); }
}

[[noreturn]] void starve(std::uint32_t timeout) {
    switch(timeout) {
    case 0:  armAndStarve<W50ms>(false);
    case 1:  armAndStarve<W200ms>(false);
    case 2:  armAndStarve<W1s>(false);
    case 3:  armAndStarve<WMaxMicro>(false);
    case 4:  armAndStarve<WCoarse>(false);
    default: armAndStarve<WPause>(false);
    }
}

// Does the counter run at the rate the driver computed? CTRL.TIME sampled against the TIMER over
// 20 ms, and the value a feed loads. RP2350 only: on the RP2040 CTRL.TIME does not follow the
// counter (Watchdog::remainingTicks(); the timeout steps measure the RP2040's rate instead).
template<typename W>
void rateCheck(std::string_view name) {
    W::arm();
    W::feed();
    auto const time0 = timeRaw();
    auto const t0    = timerLow();
    while(timerLow() - t0 < 20'000U) {}
    auto const time1 = timeRaw();
    auto const t1    = timerLow();
    W::disarm();

    // right after the feed: LOAD, less what passed before the read (a few ticks at most)
    checkRange("load_after_feed",
               time0,
               static_cast<std::int64_t>(W::reloadValue)
                 - 8 * static_cast<std::int64_t>(W::decrementsPerTick),
               W::reloadValue,
               "");
    // decrements per second, expected 1 / tick period. +-0.1 %: 1 decrement and 1 us of TIMER
    // resolution in a 20 ms window are 0.01 %
    auto const measured
      = static_cast<std::int64_t>(time0 - time1) * 1'000'000 / static_cast<std::int64_t>(t1 - t0);
    auto const expected
      = static_cast<std::int64_t>(W::decrementsPerTick) * 1'000'000'000 / W::tickPeriod.count();
    UC_LOG_I("WATCHDOG|INFO|{}: {} decrements in {} us", name, time0 - time1, t1 - t0);
    checkRange(name, measured, expected - expected / 1000, expected + expected / 1000, "/s");
}

// Feeding every 20 ms keeps a 200 ms watchdog quiet for 2 s (ten timeouts). The RP2350 also reads
// the counter, which never drops below what 20 ms (plus the loop's slack) takes off it; on the
// RP2040 (CTRL.TIME not readable) not being reset is the whole check - a reset here is judged a
// FAIL by the next boot (tour.expect).
// a template: the RP2040 branch must be a discarded one (remainingTicks() is RP2350 only)
template<typename W>
void feedCheck() {
    W::arm();
    auto const    start    = HW::TimerClock::now();
    auto          lastFeed = start;
    std::uint32_t lowest   = W::ticks;
    std::uint32_t feeds    = 0;
    while(HW::TimerClock::now() - start < 2s) {
        auto const now = HW::TimerClock::now();
        if(now - lastFeed >= 20ms) {
            W::feed();
            lastFeed = now;
            ++feeds;
        }
        if constexpr(!rp2040) {
            auto const r = W::remainingTicks();
            if(r < lowest) { lowest = r; }
        }
    }
    W::disarm();
    checkRange("fed_feeds", feeds, 99, 101, "");
    if constexpr(!rp2040) {
        UC_LOG_I("WATCHDOG|INFO|fed {} times in 2 s, lowest remaining {} ticks", feeds, lowest);
        // 20 ms = 20000 ticks; 1 ms of slack for the loop
        checkRange("fed_lowest_remaining",
                   lowest,
                   static_cast<std::int64_t>(W::ticks) - 21'000,
                   W::ticks,
                   " ticks");
    }
}

// The timeout as the scratch registers recorded it, against the computed one. The counter counts
// down on its tick input (RP2350 datasheet 12.9.2, md l.63984; the TICKS block, 8.5; RP2040 4.7),
// whose phase is unrelated to the feed: the first decrement comes anywhere in the tick after LOAD,
// so the reset comes up to one tick EARLY, never late by more than the reset's way through the PSM.
// The measurement itself reads short: both TIMER values are rounded down to a microsecond, and the
// last one stored was read up to one loop turn before the reset - 2 us more below. Above: 10 us for
// the TIMER's tick phase, the store loop and the PSM. Both counters divide the same clk_ref, so the
// crystal's own error (ppm) cancels.
void judgeTimeout(std::string_view     name,
                  TimeoutInfo          t,
                  std::array<std::uint32_t,
                             8> const& s) {
    auto const elapsedUs = static_cast<std::int64_t>(s[0]);
    auto const expectUs  = t.timeoutNs / 1000;
    auto const tickUs    = (t.tickNs + 999) / 1000;
    checkRange(name, elapsedUs, expectUs - tickUs - 2, expectUs + 10, "us");
}

void judgeScratch(std::uint32_t        step,
                  std::array<std::uint32_t,
                             8> const& s) {
    checkEq("scratch2_survived", s[2], pattern(step));
    checkEq("scratch3_survived", s[3], ~pattern(step));
}

void judgeReason(std::uint32_t expectForce,
                 std::uint32_t expectTimer) {
    auto const r = apply(read(WD::REASON::force), read(WD::REASON::timer));
    checkEq("reason_force", get<0>(r), expectForce);
    checkEq("reason_timer", get<1>(r), expectTimer);
    auto const cause = Kvasir::PM::resetCause();
    auto const want  = expectForce != 0 ? Kvasir::PM::ResetCause::watchdogForce
                                        : Kvasir::PM::ResetCause::watchdogTimer;
    checkEq("reset_cause", static_cast<std::uint32_t>(cause), static_cast<std::uint32_t>(want));
    checkEq("caused_reset", W1s::causedReset() ? 1U : 0U, 1U);
}

// The boot after step k's reset.
void judge(std::uint32_t        k,
           std::uint32_t        ctrlAtBoot,
           std::array<std::uint32_t,
                      8> const& s) {
    auto const& step = steps[k];
    checkingStep     = k;
    UC_LOG_I("WATCHDOG|JUDGE|{}|{}", k, step.what);
    switch(step.kind) {
    case Kind::rate:
    case Kind::feed:
    case Kind::powman:
        tally(false, step.what, 0);
        UC_LOG_E("WATCHDOG|CHECK|{}|reset|no reset|FAIL", step.what);
        break;
    case Kind::trigger:
        judgeReason(1, 0);
        judgeScratch(k, s);
        judgePowman();
        break;
    case Kind::bootromReboot:
        // RP2350: the boot ROM's reboot() arms the timer (LOAD = 1 ms, pico-bootrom-rp2350
        // varm_apis.c), REASON says TIMER; RP2040: Kvasir's raw CTRL.TRIGGER path, FORCE.
        judgeReason(rp2040 ? 1U : 0U, rp2040 ? 0U : 1U);
        if constexpr(rp2040) {
            judgeScratch(k, s);
        } else {
            // the boot ROM's reboot() writes its p0/p1 into SCRATCH2/3 (RP2350 datasheet
            // 5.4.8.24, md l.22810), even for a NORMAL reboot; Kvasir passes 0, 0
            checkEq("bootrom_reboot_scratch2_p0", s[2], 0);
            checkEq("bootrom_reboot_scratch3_p1", s[3], 0);
        }
        // both paths clear SCRATCH4 (the watchdog boot vector's magic) before the reset
        checkEq("bootrom_reboot_cleared_scratch4", s[4], 0);
        // the reboot leaves the RP2350's ENABLE set (its 1 ms watchdog, PAUSE bits cleared - the
        // watchdog is reset by chip-level resets only, 12.9.1); FirstInitStep stops it
        // (127_clean_start step 8 shows the case), so main finds it off on both chips
        checkEq("bootrom_reboot_left_enable", (ctrlAtBoot >> 30) & 1U, 0U);
        judgePowman();
        break;
    case Kind::timeout:
        judgeReason(0, 1);
        judgeTimeout(step.what, timeouts[step.timeout], s);
        judgeScratch(k, s);
        // a timeout leaves ENABLE as it was too; FirstInitStep stops it before main (see above)
        checkEq("timeout_left_enable", (ctrlAtBoot >> 30) & 1U, 0U);
        break;
    case Kind::info:
        {
            // PAUSE_JTAG on: a printer's RTT reads stop the counter for their bus accesses
            // (Table 1359 bit 24). How much longer than 1 s it took is what that cost.
            auto const elapsedUs = static_cast<std::int64_t>(s[0]);
            UC_LOG_I("WATCHDOG|INFO|{}|{}us|1000000us + the time JTAG held the bus",
                     step.what,
                     elapsedUs);
            break;
        }
    }
}

void judgePause(std::array<std::uint32_t,
                           8> const& s) {
    auto const runUs = static_cast<std::int64_t>(s[0]);
    // The TIMER pauses while core 0 is halted too (TIMER DBGPAUSE reset 0x6, RP2350 datasheet
    // 12.8, RP2040 4.6): it counts run time. The AON timer (RP2350) does not: wall time.
    auto const wallMs = static_cast<std::int64_t>(tour.aonLast - tour.aonStart);
    UC_LOG_I(
      "WATCHDOG|PAUSE|run {} us (TIMER), wall {} ms (AON timer, RP2350 only), so halted "
      "~{} ms",
      runUs,
      wallMs,
      rp2040 ? 0 : wallMs - runUs / 1000);
    // Never early (beyond judgeTimeout's tick + 2 us): a watchdog that ran on through a halt
    // fires at 1 s of WALL time, i.e. with less than 1 s of run time. Late by JTAG pauses
    // (PAUSE_JTAG is on here) up to 5 %.
    checkRange("pause_on_debug_run_time", runUs, 1'000'000 - 3, 1'050'000, "us");
}

void report() {
    for(std::size_t i = 0; i != Tour::kept && i != tour.failed; ++i) {
        UC_LOG_E("WATCHDOG|FAILED|step {}|{}|measured {}",
                 tour.failStep[i],
                 std::string_view{tour.failName[i]},
                 tour.failMeasured[i]);
    }
    UC_LOG_I("WATCHDOG|DONE|ok={}|failed={}", tour.ok, tour.failed);
}
}   // namespace

#ifdef KVASIR_CHIP_RP2040
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::TimerClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;
#else
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::TimerClock,
                                         AonTimer,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;
#endif

int main() {
    // Before anything: what the reset left in the watchdog. Then disarm it - a watchdog left
    // ENABLED by the boot ROM's reboot (or by a timeout) with nothing feeding it is a reset waiting
    // for whatever next writes LOAD.
    auto const ctrlAtBoot = ctrlRaw();
    auto const timeAtBoot = timeRaw();
    auto const s          = scratch();
    W1s::disarm();

    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    UC_LOG_I("WATCHDOG|BOOT|cause={}|sources={}|caused_reset={}|ctrl={:#010x}|time={}",
             cause,
             Kvasir::PM::resetSources(),
             W1s::causedReset(),
             ctrlAtBoot,
             timeAtBoot);
    UC_LOG_I(
      "WATCHDOG|SCRATCH|{:#010x} {:#010x} {:#010x} {:#010x} {:#010x} {:#010x} {:#010x} {:#010x}",
      s[0],
      s[1],
      s[2],
      s[3],
      s[4],
      s[5],
      s[6],
      s[7]);

    bool const watchdogCause = cause == Kvasir::PM::ResetCause::watchdogForce
                            || cause == Kvasir::PM::ResetCause::watchdogTimer;
    bool const ours
      = watchdogCause && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect = 0;
    if(ours) { awaitPrinterIfOneWasThere(); }

    if(ours && tour.pause == 1) {
        tour.pause   = 0;
        checkingStep = steps.size();   // the pause check, after the tour's last step
        judgePause(s);
        report();
    } else if(ours && tour.next != 0 && tour.next <= steps.size()) {
        judge(tour.next - 1, ctrlAtBoot, s);
    } else {
        UC_LOG_I("89_watchdog_check: reset cause {}: the tour starts ({} steps)",
                 cause,
                 steps.size());
        tour.magic               = Tour::magicValue;
        tour.next                = 0;
        tour.pause               = 0;
        tour.printerWasListening = 0;
        tour.ok                  = 0;
        tour.failed              = 0;
        // causedReset() agrees with the reset cause on a boot that is not ours too (after a flash
        // both say no: the RP2350's debugger warm reset clears REASON, Table 1361; the RP2040 keeps it,
        // Table 569, and its reset cause tells the reset of the cores alone by the clocks)
        checkEq("caused_reset_matches_cause",
                W1s::causedReset() ? 1U : 0U,
                watchdogCause ? 1U : 0U);
    }

    while(tour.next < steps.size()) {
        auto const  k    = tour.next;
        auto const& step = steps[k];
        tour.next        = k + 1;
        if(!step.available) {
            UC_LOG_I("WATCHDOG|SKIP|{}|{}|not on this chip", k, step.what);
            continue;
        }
        checkingStep = k;
        UC_LOG_I("WATCHDOG|STEP|{}|{}", k, step.what);
        tour.expect = Tour::expectValue;   // a reset during an in-boot step is judged a FAIL
        switch(step.kind) {
        case Kind::rate:
            if(step.timeout == 2) {
                rateCheck<W1s>(step.what);
            } else {
                rateCheck<WCoarse>(step.what);
            }
            break;
        case Kind::feed:   feedCheck<W200ms>(); break;
        case Kind::powman: powmanLposcCheck(); break;
        case Kind::trigger:
            writePatterns(k);
            beforeReset();
            W1s::trigger();
        case Kind::bootromReboot:
            writePatterns(k);
            // pico-sdk's "not a reboot" value, to see the reboot clear it
            apply(write(WD::SCRATCH4::FULLREGISTER, 0x6AB7'3121U));
            beforeReset();               // its announcement is the one the printer acts on
            Kvasir::Bootrom::reboot();   // announces again: unarmed by then, returns at once
        case Kind::timeout:
        case Kind::info:
            writePatterns(k);
            UC_LOG_I("WATCHDOG|ARM|{}|{} us, tick {} ns, then no feed",
                     step.what,
                     timeouts[step.timeout].timeoutNs / 1000,
                     timeouts[step.timeout].tickNs);
            if(step.kind == Kind::info) {
                // no announce: the printer is meant to be reading while this one counts down
                auto const until = Clock::now() + 3s;
                while(Clock::now() < until) {}
            } else {
                // the printer stays away until the timeout has fired and the next boot runs
                beforeReset(std::chrono::ceil<std::chrono::milliseconds>(
                              std::chrono::nanoseconds{timeouts[step.timeout].timeoutNs})
                            + 1s);
            }
            starve(step.timeout);
        }
        tour.expect = 0;
    }

    if(tour.next == steps.size()) {
        tour.next = steps.size() + 1;   // reported once
        report();
    }

    UC_LOG_I("89_watchdog_check: idle; write 1 into `request` for the pause-on-debug check");
    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        if(auto const r = request; r != 0) {
            request = 0;
            if(r == 1) {
                UC_LOG_I(
                  "WATCHDOG|PAUSE|armed {} us with pause on debug, not fed: halt the core "
                  "now for a few seconds, the reset comes 1 s of run time after this line",
                  WPause::timeout.count() / 1000);
                tour.pause  = 1;
                tour.expect = Tour::expectValue;
                armAndStarve<WPause>(!rp2040);
            }
            UC_LOG_W("request {}: nothing to do (1 = the pause check)", r);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
