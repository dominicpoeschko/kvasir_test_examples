// 03_gpio_input: reading a pin. A push button between D5 (GPIO5) and GND, debounced by
// polling, drives the LED and a press counter.
//
// What it shows
//   - an input with the pad's internal pull-up: action(Kvasir::Io::Action::inputPU, pin)
//   - reading it: get<0>(apply(read(pin)))
//   - a small debounce: the level has to be stable for four samples 5 ms apart; the
//     debouncer is constexpr, so a static_assert runs a bounce through it at build time
//   - edge detection in software (press = stable high -> stable low)
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

namespace HW {
struct PinConfig : PinConfigBase {
    // `makeInput(pin)` would give a floating input; the button needs the pull-up so the pin
    // reads high until it is pressed to GND. The other pull options are inputPD (pull-down)
    // and inputPN / makeInput (none).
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
// The raw pin: true while the button is pressed (the pull-up makes idle = high).
bool buttonPressed() { return !get<0>(apply(read(HW::Pin::button{}))); }

constexpr auto samplePeriod = 5ms;

// Debounce by agreement: a new level is taken over once `Samples` consecutive samples agree.
struct Debounce {
    static constexpr int samples = 4;

    bool level{false};   // the debounced state
    int  agree{0};

    // Returns true when the debounced level changed.
    constexpr bool sample(bool raw) {
        if(raw == level) {
            agree = 0;
            return false;
        }
        if(++agree < samples) { return false; }
        level = raw;
        agree = 0;
        return true;
    }
};

// How long a level has to hold before it counts; a bounce shorter than this is invisible.
constexpr auto settleTime = Debounce::samples * samplePeriod;

// The debouncer at build time: three agreeing samples and a bounce back are not a press,
// the fourth agreeing sample is, and it reports the change exactly once.
static_assert([] {
    Debounce d{};
    bool     changed = false;
    for(int i = 0; i < Debounce::samples - 1; ++i) { changed |= d.sample(true); }
    changed |= d.sample(false);   // a bounce: back to square one
    for(int i = 0; i < Debounce::samples - 1; ++i) { changed |= d.sample(true); }
    if(changed || d.level) { return false; }
    if(!d.sample(true) || !d.level) { return false; }   // the fourth in a row
    return !d.sample(true);                             // and no second report
}());
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("03_gpio_input: button between D5 (GPIO{}) and GND, LED follows it; {} to settle",
             Kvasir::Io::pinNumber(HW::Pin::button{}),
             settleTime);

    // The sampling rhythm: one debouncer sample per SamplePeriod (common/Periodic.hpp).
    HW::Every<Clock> sample{samplePeriod};
    Debounce         button{};
    std::uint32_t    presses   = 0;
    auto             pressedAt = Clock::now();

    while(true) {
        if(sample.due()) {
            if(button.sample(buttonPressed())) {
                if(button.level) {
                    ++presses;
                    pressedAt = Clock::now();
                    apply(set(HW::Pin::led{}));
                    UC_LOG_I("press #{}", presses);
                } else {
                    auto const held = std::chrono::duration_cast<std::chrono::milliseconds>(
                      Clock::now() - pressedAt);
                    apply(clear(HW::Pin::led{}));
                    UC_LOG_I("release after {}", held);
                }
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
