// 52_i2c_lcd1602: a 16 x 2 character LCD on the common PCF8574 backpack. The top line
// cycles through a few messages every two seconds, the bottom line shows the uptime. A
// chip that never answers, driven through the I2C device engine. pico-examples'
// i2c/lcd_1602_i2c.
//
// What it shows
//   - Chips::Lcd1602 (kvasir_devices/.../I2C/chips/Hd44780Pcf8574.hpp): an HD44780 behind
//     a PCF8574, so every LCD byte is four port bytes (nibbles with E pulsed); the
//     description's Init is the data sheet's 4-bit initialisation, and a Line write group
//     (two items) sends a row's address plus ColumnCount characters in one transaction -
//     the bus's callback storage is sized from that transaction (L::Line::Bytes)
//   - the messages as a constexpr table of rows, centred at build time and checked
//     against the row width by static_assert (and cut, not overrun, by the function
//     itself if one is ever longer); set<Line>(row, text) from the loop
//   - the uptime as a std::chrono duration split by hh_mm_ss, formatted into a row by a
//     constexpr function whose output is checked at build time
//   - Control (display / cursor / blink) and BacklightOn as further write groups
//   - a chip with no reads: valid() is up(), and an absent display is parked and probed
//     like any other device
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Hd44780Pcf8574.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

namespace Chips = Kvasir::I2C::Chips;
using L         = Chips::Lcd1602;   // Hd44780Pcf8574<16, 2>

using Clock = HW::SystickClock;
// The PCF8574 is a 100 kHz part; a row is L::Line::Bytes on the wire, which is what the
// bus's callback storage has to hold.
using I2c = HW::I2cBus<Clock, 100'000, 4, L::Line::bytes>;

using Lcd = Kvasir::I2C::Device<I2c, Clock, L>;   // 0x27; At<0x3F> for the A part

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace {
constexpr auto messagePeriod = 2s;
constexpr auto uptimeTick    = 1s;
constexpr auto logPeriod     = 10s;
constexpr auto blinkFor      = 3s;   // the cursor blinks this long at the top of every minute
static_assert(logPeriod % uptimeTick == 0s);

constexpr std::array<std::string_view, 5> messageTexts{"Kvasir RP2350",
                                                       "one engine,",
                                                       "43 descriptions",
                                                       "no state machine",
                                                       "per chip"};

// A message longer than the row would be cut by centred(); make it a build error instead.
static_assert(std::ranges::all_of(messageTexts,
                                  [](std::string_view s) { return s.size() <= L::columnCount; }),
              "every message fits the LCD's row");

// A row centred in the display's columns. A string longer than the row is cut to it: the
// padding is computed from what fits, so it cannot go negative and wrap.
constexpr L::Text centred(std::string_view s) {
    L::Text t{};
    t.chars.fill(' ');
    auto const shown = std::min(s.size(), L::columnCount);
    auto const pad   = (L::columnCount - shown) / 2;
    for(std::size_t i = 0; i < shown; ++i) { t.chars[pad + i] = s[i]; }
    return t;
}

static_assert(centred("a string that is longer than the row") == L::Text::of("a string that is"));

// The five rows, padded once at build time rather than every two seconds.
constexpr auto messages = [] {
    std::array<L::Text, messageTexts.size()> m{};
    for(std::size_t i = 0; i < m.size(); ++i) { m[i] = centred(messageTexts[i]); }
    return m;
}();
static_assert(messages[4] == L::Text::of("    per chip    "));

// "  up HH:MM:SS" from a duration, hours capped at two digits. hh_mm_ss does the split.
constexpr std::size_t uptimeInset = 2;
constexpr std::size_t uptimeWidth = std::string_view{"up HH:MM:SS"}.size();
static_assert(uptimeInset + uptimeWidth <= L::columnCount,
              "the uptime fits the row");

constexpr L::Text uptimeRow(std::chrono::seconds up) {
    std::chrono::hh_mm_ss<std::chrono::seconds> const hms{up};
    auto const h     = static_cast<unsigned>(hms.hours().count() % 100);
    auto const m     = static_cast<unsigned>(hms.minutes().count());
    auto const s     = static_cast<unsigned>(hms.seconds().count());
    auto const digit = [](unsigned v) { return static_cast<char>('0' + v); };

    L::Text t{};
    t.chars.fill(' ');
    std::array<char, uptimeWidth> const text{'u',
                                             'p',
                                             ' ',
                                             digit(h / 10),
                                             digit(h % 10),
                                             ':',
                                             digit(m / 10),
                                             digit(m % 10),
                                             ':',
                                             digit(s / 10),
                                             digit(s % 10)};
    std::ranges::copy(text, t.chars.begin() + uptimeInset);
    return t;
}

static_assert(uptimeRow(0s) == L::Text::of("  up 00:00:00"));
static_assert(uptimeRow(1h + 2min + 3s) == L::Text::of("  up 01:02:03"));
static_assert(uptimeRow(100h - 1s) == L::Text::of("  up 99:59:59"));
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("52_i2c_lcd1602: {} ({} x {}) at {:#04x} on I2C{}, a message every {}",
             Lcd::Chip::name,
             L::columnCount,
             L::lineCount,
             Lcd::address,
             HW::Board::i2cInstance,
             messagePeriod);

    Lcd lcd{};

    auto const           start = Clock::now();
    HW::Every<Clock>     message{messagePeriod, start};
    HW::Every<Clock>     second{uptimeTick, start};
    std::size_t          which = 0;
    std::chrono::seconds uptime{0};

    while(true) {
        I2c::turn();
        lcd.turn();

        if(message.due()) {
            lcd.set<L::Line>(0, messages[which]);
            which = (which + 1) % messages.size();
        }

        if(second.due()) {
            lcd.set<L::Line>(1, uptimeRow(uptime));
            uptime += uptimeTick;

            // The cursor blinks for the first seconds of every minute, to show Control.
            std::chrono::hh_mm_ss<std::chrono::seconds> const hms{uptime};
            lcd.set<L::Control>(hms.seconds() < blinkFor ? L::Control::blink : L::Control::on);

            if(uptime % logPeriod == 0s) {
                apply(toggle(HW::Pin::led{}));
                UC_LOG_I("up {}: {} line writes, {}, {} errors",
                         uptime,
                         lcd.writes<L::Line>(),
                         lcd.link(),
                         lcd.errors());
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
