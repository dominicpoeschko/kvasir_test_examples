// 67_aon_timer: a wall clock in hardware. On the RP2350 the always-on timer, its
// replacement for an RTC: a 64-bit millisecond counter in the always-on domain, ticking
// from the crystal. On the RP2040 the RTC itself: a calendar counter (year to second) fed
// from the crystal. Either is set here to a wall-clock epoch (the build's date and time)
// and read once a second as a date and time; the SysTick clock is shown next to it to see
// the two agree. pico-examples' rtc/hello_rtc.
//
// What it shows
//   - Kvasir::Powman::AonTimer<CrystalHz> (chip/rp_common/Powman.hpp): the POWMAN timer
//     with its 1 kHz tick derived from the crystal (or the low-power oscillator with
//     UseCrystal = false), now() / set(), and the password every POWMAN write needs
//   - a millisecond counter as a calendar: the counter is a std::chrono::sys_time, and
//     <chrono>'s calendar types (floor<days>, year_month_day, hh_mm_ss) split it, so no
//     civil-from-days arithmetic lives here and a year, a month and a day are distinct types
//   - the build's date and time parsed from __DATE__ / __TIME__ by a consteval function
//     into a constexpr sys_seconds, with a static_assert that the parse made sense: a
//     mis-parse is a build error, not a clock set to 1970
//   - what "always on" buys: the counter runs through a software reset and the
//     low-power states, so a set() survives a reboot. Checked here: the first boot shows three
//     seconds, keeps the last reading in .noInit and reboots itself (Bootrom::reboot,
//     announced); the next boot's clock must not be behind that reading. Setting TIMER.RUN
//     loads SET_TIME (RP2350 datasheet 6.4, POWMAN TIMER.RUN), so a restart that does not carry
//     the count into SET_TIME first falls back to the last set() - the build time here
//   - on the RP2040, Kvasir::Rtc::Rtc<CrystalHz> (chip/rp_common/Rtc.hpp): clk_rtc from the
//     crystal, the block's own 1 Hz divider, set() / now() in calendar fields, and the
//     DateTime <-> Unix seconds conversions the hardware does not do (the RTC does not run
//     through a reset: every boot sets it again); the chip is told apart by
//     __has_include, the chip package's own idiom
//   - on the RP2040, the RTC's recovery: set() waits for the block, bounded, and when clk_rtc
//     does not run it sets clk_rtc up again and loads once more; the example stops clk_rtc after
//     the first set() (as another owner of CLOCKS or a dead crystal would) and sets it again
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

#ifdef KVASIR_CHIP_RP2040
    #include <chip/rp_common/Rtc.hpp>
#else
    #include <chip/rp_common/BootromReboot.hpp>
    #include <chip/rp_common/Powman.hpp>
#endif
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

#ifdef KVASIR_CHIP_RP2040
using WallClock = Kvasir::Rtc::Rtc<HW::crystalSpeed>;
#else
using WallClock = Kvasir::Powman::AonTimer<HW::crystalSpeed>;
#endif

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         WallClock>;

namespace {
// The wall clock's reading: a point on the system clock's timeline (Unix epoch) with
// millisecond precision, which is what the counter holds.
using WallTime = std::chrono::sys_time<std::chrono::milliseconds>;

constexpr auto period = 1s;

// The two blocks behind one face. The RTC counts whole seconds, so on the RP2040 the
// milliseconds are always a multiple of 1000.
#ifdef KVASIR_CHIP_RP2040
WallTime wallNow() { return WallTime{std::chrono::seconds{WallClock::now().toUnixSeconds()}}; }

// false: the RTC did not answer, also after clk_rtc was set up again (Rtc.hpp)
bool wallSet(WallTime t) {
    return WallClock::set(Kvasir::Rtc::DateTime::fromUnixSeconds(
      std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count()));
}

// clk_rtc stopped under the running RTC, as another owner of CLOCKS (or a crystal that stopped) would leave it
void stopClkRtc() {
    using Clk = Kvasir::Peripheral::CLOCKS::Registers<>;
    apply(clear(Clk::CLK_RTC_CTRL::enable));
}

// The RTC block is reset at every boot: it never keeps running.
bool wallKeptRunning() { return WallClock::running(); }

constexpr std::string_view wallName = "RTC";
#else
WallTime wallNow() { return WallTime{WallClock::now()}; }

bool wallSet(WallTime t) {
    WallClock::set(t.time_since_epoch());
    return true;
}

// A fresh chip's counter is near zero; one that kept running across a reset is not.
bool wallKeptRunning() { return WallClock::now() >= std::chrono::years{40}; }

// The reboot check across one reset of this example's own (.noInit: the reboot keeps SRAM): the last reading the
// first boot showed, and that it rebooted to check it.
struct RebootCheck {
    static constexpr std::uint32_t magicValue = 0xA0C7'1AE5U;
    std::uint32_t                  magic;
    std::uint32_t                  rebooted;   // 1: the reboot is under way, 2: judged
    std::int64_t lastMs;   // the wall time last shown before the reboot, ms since the epoch
};

// volatile: uninitialised and read back after the reset (LTO would narrow it otherwise)
[[gnu::section(".noInit")]] RebootCheck volatile rebootCheck;

constexpr unsigned ticksBeforeReboot = 3;

constexpr std::string_view wallName = "POWMAN timer";
#endif

// The build's date and time: the epoch the timer is set to when it is found not running (a
// cold boot); after a reset it keeps counting. Parsed at compile time; the parse can only
// fail to a build error, never to a wrong date.
struct BuildStamp {
    std::chrono::year_month_day date;
    std::chrono::seconds        timeOfDay;
};

consteval std::optional<BuildStamp> parseBuildStamp(std::string_view date,     // "Sep  6 2026"
                                                    std::string_view time) {   // "14:03:07"
    using namespace std::chrono;
    constexpr std::string_view months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    if(date.size() != 11 || time.size() != 8) { return std::nullopt; }
    auto const digit = [](char c) { return c == ' ' ? 0 : c - '0'; };
    auto const found = months.find(date.substr(0, 3));
    if(found == std::string_view::npos || found % 3 != 0) { return std::nullopt; }
    auto const monthNumber = static_cast<unsigned>(found / 3 + 1);
    auto const dayNumber   = static_cast<unsigned>(digit(date[4]) * 10 + digit(date[5]));
    auto const yearNumber
      = digit(date[7]) * 1000 + digit(date[8]) * 100 + digit(date[9]) * 10 + digit(date[10]);
    year_month_day const ymd{year{yearNumber}, month{monthNumber}, day{dayNumber}};
    if(!ymd.ok()) { return std::nullopt; }
    auto const h = digit(time[0]) * 10 + digit(time[1]);
    auto const m = digit(time[3]) * 10 + digit(time[4]);
    auto const s = digit(time[6]) * 10 + digit(time[7]);
    if(h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59) { return std::nullopt; }
    return BuildStamp{ymd, hours{h} + minutes{m} + seconds{s}};
}

// The parse against a date spelled in <chrono>'s own calendar (the same instant as Unix
// time 1788703387).
static_assert(parseBuildStamp("Sep  6 2026",
                              "14:03:07")
                .transform([](BuildStamp b) {
                    using namespace std::chrono;
                    return sys_days{b.date} + b.timeOfDay
                        == sys_days{2026y / September / 6} + 14h + 3min + 7s;
                })
                .value_or(false));
static_assert(!parseBuildStamp("Foo  6 2026",
                               "14:03:07")
                 .has_value());
#ifdef __clang__
    #pragma clang diagnostic push
    #pragma clang diagnostic ignored "-Wdate-time"
#endif
constexpr auto build = parseBuildStamp(__DATE__, __TIME__);
#ifdef __clang__
    #pragma clang diagnostic pop
#endif
static_assert(build.has_value(),
              "__DATE__ / __TIME__ did not parse");

constexpr std::chrono::sys_seconds buildEpoch
  = std::chrono::sys_days{build->date} + build->timeOfDay;
static_assert(buildEpoch
                > std::chrono::sys_days{std::chrono::year{2024} / std::chrono::January / 1},
              "the build epoch is before this example was written");
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("67_aon_timer: {} from the {} Hz crystal, read every {}",
             wallName,
             HW::crystalSpeed,
             period);

    if(!wallKeptRunning()) {
        auto const before = wallNow();
        if(wallSet(WallTime{buildEpoch})) {
            UC_LOG_I("clock was at {}: set to the build time", before);
        } else {
            UC_LOG_E("clock was at {}: the {} did not take the build time", before, wallName);
        }
#ifdef KVASIR_CHIP_RP2040
        stopClkRtc();
        bool const again = wallSet(WallTime{buildEpoch});
        UC_LOG_I("clk_rtc stopped, set again: {} (clk_rtc set up {} time(s) by set())",
                 again ? std::string_view{"ok"} : std::string_view{"FAILED"},
                 WallClock::clockRestarts());
#endif
    } else {
        UC_LOG_I("clock kept running across the reset: {}", wallNow());
    }
#ifndef KVASIR_CHIP_RP2040
    // the boot ROM's reboot is a watchdog reset; any other boot (a flash, a reset from outside) starts the check over
    auto const cause     = Kvasir::PM::resetCause();
    bool const ourReboot = cause == Kvasir::PM::ResetCause::watchdogTimer
                        || cause == Kvasir::PM::ResetCause::watchdogForce;
    if(ourReboot && rebootCheck.magic == RebootCheck::magicValue && rebootCheck.rebooted == 1) {
        // the clock after the reboot against the last reading before it: behind it is a clock that fell back
        auto const gap
          = std::chrono::milliseconds{wallNow().time_since_epoch().count() - rebootCheck.lastMs};
        rebootCheck.rebooted = 2;
        if(gap >= 0ms) {
            UC_LOG_I("AON|CHECK|kept_running_across_reboot|{} after the last reading|>= 0ms|ok",
                     gap);
        } else {
            UC_LOG_E("AON|CHECK|kept_running_across_reboot|{} after the last reading|>= 0ms|FAIL",
                     gap);
        }
    } else if(!ourReboot || rebootCheck.magic != RebootCheck::magicValue) {
        rebootCheck.magic    = RebootCheck::magicValue;
        rebootCheck.rebooted = 0;
    }
    unsigned ticks = 0;
#endif

    auto const       sysStart = Clock::now();
    auto const       aonStart = wallNow();
    HW::Every<Clock> tick{period};

    while(true) {
        if(tick.due()) {
            auto const wall = wallNow();
            // The calendar split: whole days since the epoch make the date, the rest of
            // the day the time.
            auto const midnight = std::chrono::floor<std::chrono::days>(wall);
            std::chrono::year_month_day const                      date{midnight};
            std::chrono::hh_mm_ss<std::chrono::milliseconds> const time{wall - midnight};
            // The two clocks since main() started: the crystal-derived tick and SysTick from
            // the PLL, both from the same crystal, should stay within a millisecond.
            auto const aonElapsed = wall - aonStart;
            auto const sysElapsed
              = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - sysStart);
            apply(toggle(HW::Pin::led{}));
            UC_LOG_I("{}-{:02}-{:02} {:02}:{:02}:{:02} UTC ({}; SysTick {} since start, aon {})",
                     static_cast<int>(date.year()),
                     static_cast<unsigned>(date.month()),
                     static_cast<unsigned>(date.day()),
                     time.hours().count(),
                     time.minutes().count(),
                     time.seconds().count(),
                     wall,
                     sysElapsed,
                     aonElapsed);
#ifndef KVASIR_CHIP_RP2040
            if(rebootCheck.rebooted == 0 && ++ticks == ticksBeforeReboot) {
                rebootCheck.lastMs   = wall.time_since_epoch().count();
                rebootCheck.rebooted = 1;
                UC_LOG_I("AON|REBOOT|the last reading kept, rebooting to check the clock runs on");
                auto const until = Clock::now() + 50ms;   // the line has to leave first
                while(Clock::now() < until) {}
                Kvasir::Bootrom::reboot();
            }
#endif
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
