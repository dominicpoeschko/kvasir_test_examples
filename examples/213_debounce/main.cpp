// 213_debounce: a push button between the board's button pin and GND, debounced with
// Kvasir::Debounce (kvasir_devices Devices/Debounce.hpp). The log shows both sides: every raw
// edge the loop reads, and each debounced press and release with how long after the burst's
// first and last raw edge it came.
//
// What it shows
//   - Kvasir::Debounce<Clock>{rise, fall, initial}: one bool against the clock's own duration
//     (integer SysTick ticks, no float), a settle time per direction - a press counts after
//     5 ms, a release after 20 ms (longer than a contact's drop-outs in the middle of a press)
//   - the rule: a level counts once the pin has read it without a break for the settle time, so
//     the debounced edge comes a settle time after the LAST bounce, and a spike or a drop-out
//     shorter than it is no edge at all
//   - update(raw, now) on every loop turn, value() for the LED, the initial level read at start
//   - the same rule at build time: a static_assert runs a bouncing press through it
#include "Board.hpp"

#include <array>
#include <chrono>
#include <kvasir/Devices/Debounce.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

namespace HW {
struct PinConfig : PinConfigBase {
    // the pull-up holds the pin high until the button pulls it to GND
    static constexpr auto initStepPinConfig
      = list(makeOutput(Pin::led{}), action(Kvasir::Io::Action::inputPU, Pin::button{}));
};
}   // namespace HW

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig>;

namespace {
using Debounce = Kvasir::Debounce<Clock>;

// A press waits out a spike on the wire (and is late by as much); a release waits out the
// contact's drop-outs while it is held.
constexpr auto pressSettle   = 5ms;
constexpr auto releaseSettle = 20ms;

// A raw edge after this long without one starts a new burst; a burst logs this many raw edges,
// the rest are only counted.
constexpr auto quiet    = 100ms;
constexpr int  rawLines = 8;

// The raw pin: true while the button is pressed (the pull-up makes idle = high).
bool pressed() { return !get<0>(apply(read(HW::Pin::button{}))); }

// a log argument is a string_view: remote_fmt has no formatter for a bare char pointer
std::string_view upDown(bool down) { return down ? "down" : "up"; }

std::chrono::microseconds us(Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::microseconds>(d);
}

// The rule at build time, on the board's own clock type: pin samples (time, pressed).
struct Sample {
    std::chrono::microseconds at;
    bool                      pressed;
};

// closes at 0, bounces open at 1 ms, closes for good at 3 ms: 4.9 ms later still no press
constexpr std::array<Sample, 4> bouncingClose{
  {{0us, true}, {1ms, false}, {3ms, true}, {7900us, true}}
};
// held: a 19 ms drop-out (open from 20 ms, closed again at 39 ms) is no release; open for good
// from 50 ms, 19 ms later still no release
constexpr std::array<Sample, 5> dropOutThenOpen{
  {{20ms, false}, {38ms, false}, {39ms, true}, {50ms, false}, {69ms, false}}
};

constexpr bool bouncingPress() {
    Debounce   d{pressSettle, releaseSettle};
    auto const at      = [](std::chrono::microseconds t) { return Clock::time_point{t}; };
    int        changes = 0;
    for(auto const& s : bouncingClose) { changes += d.update(s.pressed, at(s.at)) ? 1 : 0; }
    bool const press = changes == 0 && d.update(true, at(8ms)) && d.value();   // 5 ms after 3 ms
    for(auto const& s : dropOutThenOpen) { changes += d.update(s.pressed, at(s.at)) ? 1 : 0; }
    bool const release
      = changes == 0 && d.update(false, at(70ms)) && !d.value();   // 20 ms after 50
    return press && release;
}

static_assert(bouncingPress(),
              "a press 5 ms after its last bounce, a release 20 ms after the contact opens");
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "213_debounce: button between GPIO{} and GND; a press counts after {}, a release after {}",
      Kvasir::Io::pinNumber(HW::Pin::button{}),
      pressSettle,
      releaseSettle);

    Debounce button{pressSettle, releaseSettle, pressed()};   // no edge for the level at start
    bool     raw     = button.value();
    auto     burstAt = Clock::now();   // the first raw edge of the current burst
    auto     lastAt  = burstAt;        // the latest raw edge
    int      edges   = 0;              // raw edges in the burst
    UC_LOG_I("button {} at start", upDown(raw));

    while(true) {
        auto const now   = Clock::now();
        bool const level = pressed();
        if(level != raw) {
            raw = level;
            if(edges == 0 || now - lastAt > quiet) {
                burstAt = now;
                edges   = 0;
            }
            lastAt = now;
            ++edges;
            if(edges <= rawLines) { UC_LOG_I("raw {} +{}", upDown(level), us(now - burstAt)); }
        }
        if(button.update(level, now)) {
            if(button.value()) {
                apply(set(HW::Pin::led{}));
            } else {
                apply(clear(HW::Pin::led{}));
            }
            UC_LOG_I("debounced {}: {} raw edge(s), {} after the first, {} after the last",
                     std::string_view{button.value() ? "press" : "release"},
                     edges,
                     us(now - burstAt),
                     us(now - lastAt));
            edges = 0;
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
