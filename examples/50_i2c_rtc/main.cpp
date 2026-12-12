// 50_i2c_rtc: a real-time clock chip. A DS1307 (or a DS3231: one line) on the I2C header
// is read once a second; if its oscillator is stopped (a fresh module, a dead backup
// battery) it is set from the build's date and time. pico-examples' i2c/pcf8523_i2c and
// ds1307-style clocks; the PCF8523 description is 52's neighbour in chips/.
//
// What it shows
//   - Chips::Ds1307 (kvasir_devices/.../I2C/chips/Ds1307.hpp): the seven BCD registers
//     as a read group (Clock) with a halted flag, and a write group (SetTime) that writes
//     all seven with the oscillator started
//   - set<SetTime>(time) from the loop: at most once per boot, the first time a reading
//     says the oscillator is stopped; the readings after that show it running
//   - a consteval parse of __DATE__ / __TIME__ into a namespace-scope constant, with
//     static_asserts on every field: the build is a good enough clock to start from, and a
//     mis-parse is a build error with a message, not a wrong clock (67 does the same
//     into a sys_seconds)
//   - the bus as HW::I2cBus at 100 kHz (common/Buses.hpp): the DS1307 is a 100 kHz part
#include "Board.hpp"
#include "Buses.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Ds1307.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock, 100'000>;

namespace Chips = Kvasir::I2C::Chips;
using RtcChip
  = Chips::Ds1307;   // Chips::Ds3231 for the other one (same address, plus a temperature)
using Rtc = Kvasir::I2C::Device<I2c, Clock, RtcChip>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace {
// __DATE__ is "Sep  6 2026", __TIME__ "14:03:07": the build as a starting time. (The
// warning that this makes the build irreproducible is the point here.) consteval: there
// is no runtime version of this function, and a string the parser does not understand (a
// month it cannot find) comes back empty, which the static_assert below turns into a
// build error that says so - not a wrong clock on the bus.
consteval std::optional<RtcChip::Time> parseBuildTime(std::string_view date,
                                                      std::string_view time) {
    constexpr std::string_view months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    auto const digit = [](char c) { return static_cast<std::uint8_t>(c == ' ' ? 0 : c - '0'); };
    if(date.size() != 11 || time.size() != 8) { return std::nullopt; }
    auto const month = months.find(date.substr(0, 3));
    if(month == std::string_view::npos || month % 3 != 0) { return std::nullopt; }
    RtcChip::Time t{};
    t.month   = static_cast<std::uint8_t>(month / 3 + 1);
    t.day     = static_cast<std::uint8_t>(digit(date[4]) * 10 + digit(date[5]));
    t.year    = static_cast<std::uint8_t>(digit(date[9]) * 10 + digit(date[10]));
    t.hour    = static_cast<std::uint8_t>(digit(time[0]) * 10 + digit(time[1]));
    t.minute  = static_cast<std::uint8_t>(digit(time[3]) * 10 + digit(time[4]));
    t.second  = static_cast<std::uint8_t>(digit(time[6]) * 10 + digit(time[7]));
    t.weekday = 1;   // the chip only counts it
    return t;
}

static_assert(parseBuildTime("Sep  6 2026",
                             "14:03:07")
                .has_value());
static_assert(parseBuildTime("Sep  6 2026",
                             "14:03:07")
                ->day
              == 6);
static_assert(!parseBuildTime("Foo  6 2026",
                              "14:03:07")
                 .has_value(),
              "an unknown month");

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdate-time"
constexpr auto build = parseBuildTime(__DATE__, __TIME__);
#pragma clang diagnostic pop

static_assert(build.has_value(),
              "__DATE__ / __TIME__ did not parse");
constexpr RtcChip::Time buildTime = *build;
static_assert(buildTime.month >= 1 && buildTime.month <= 12);
static_assert(buildTime.day >= 1 && buildTime.day <= 31);
static_assert(buildTime.year <= 99);
static_assert(buildTime.hour < 24 && buildTime.minute < 60 && buildTime.second < 60);
static_assert(buildTime.year >= 26,
              "the build is not older than this file");
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("50_i2c_rtc: {} at {:#04x} on I2C{}",
             Rtc::Chip::name,
             Rtc::address,
             HW::Board::i2cInstance);

    Rtc rtc{};

    bool                        setOnce = false;   // the build time goes out at most once
    std::optional<std::uint8_t> lastSecond{};      // nothing logged yet

    while(true) {
        I2c::turn();
        rtc.turn();

        if(rtc.fresh<RtcChip::Clock>()) {
            auto const& t = rtc.latest<RtcChip::Clock>();

            // The first reading that says "stopped" sets the clock; later ones show the
            // oscillator running, and a chip that stops again is left alone.
            if(t.halted && !setOnce) {
                setOnce = true;
                rtc.set<RtcChip::SetTime>(buildTime);
                UC_LOG_W(
                  "oscillator stopped: setting the clock to the build time, 20{:02}-{:02}-{:02} "
                  "{:02}:{:02}:{:02}",
                  buildTime.year,
                  buildTime.month,
                  buildTime.day,
                  buildTime.hour,
                  buildTime.minute,
                  buildTime.second);
            }

            if(lastSecond != t.second) {
                lastSecond = t.second;
                apply(toggle(HW::Pin::led{}));
                UC_LOG_I("20{:02}-{:02}-{:02} {:02}:{:02}:{:02}{}",
                         t.year,
                         t.month,
                         t.day,
                         t.hour,
                         t.minute,
                         t.second,
                         t.halted ? std::string_view{" (halted)"} : std::string_view{""});
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
