// 05_pwm_fade: the LED breathes. GPIO7 is driven by PWM slice 3 (channel B), the duty cycle
// follows a gamma-corrected triangle.
//
// What it shows
//   - Kvasir::PWM::PWM<Pin, Config>: frequency and counter top in the config, the divider is
//     computed (and checked) at compile time, the pin is configured by the driver
//   - a driver-owned pin is *not* in PinConfig: two owners of GPIO7 would be a build error
//   - setDuty() from the loop; InitialTop is the full-scale value, and since it is a
//     compile-time fact the whole gamma ramp is a constexpr table over it
//   - the divider the driver derived, checked against the datasheet's formula by
//     static_assert instead of stated in a comment
//   - a second PWM on the board's pwm_out pin configured by `frequency` + `minTop` instead of
//     `top`: the driver searches DIV and TOP for 100 kHz exactly with TOP above minTop, at
//     compile time, and isValidFrequency() refuses at run time what would need a smaller TOP;
//     setFrequency() returns Kvasir::Result<void, PwmError>: refused, it writes nothing and says why
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/pwm.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

namespace HW {
// No pins of its own: the LED is the PWM driver's. The base still releases the GPIO blocks
// from reset, which the driver's pin configuration depends on.
struct PinConfig : PinConfigBase {};

// 1 kHz with a 12-bit counter: the divider is clk_sys * 16 / (4096 * 1 kHz) in 8.4 fixed
// point - 585 (36.6) at 150 MHz, 488 (30.5) at 125 MHz; the static_assert below holds the
// driver to that. Omit `top` and the driver picks the largest one that reaches the frequency
// exactly; `invert = true` flips the output for an active-low LED.
struct LedPwmConfig {
    static constexpr auto clockSpeed = clockSpeedValue;   // PWM counts clk_sys
    static constexpr auto frequency  = 1'000;
    static constexpr auto top        = 4095;
    static constexpr auto initDuty   = 0;
};

// No `top`: the driver picks DIV and TOP for the frequency, exactly, with TOP at least minTop
// (here: at least 1024 steps of duty resolution).
struct TonePwmConfig {
    static constexpr auto clockSpeed = clockSpeedValue;
    static constexpr auto frequency  = 100'000;
    static constexpr auto minTop     = 1024;
};
}   // namespace HW

using Clock  = HW::SystickClock;
using LedPwm = Kvasir::PWM::PWM<HW::Pin::led, HW::LedPwmConfig>;
using Tone   = Kvasir::PWM::PWM<HW::Pin::pwm_out, HW::TonePwmConfig>;

// The config gave a top, so the driver keeps it; the divider is the datasheet's formula,
// truncated to 8.4 fixed point, from the *board's* clock rather than one chip's 150 MHz.
static_assert(LedPwm::initialTop == HW::LedPwmConfig::top,
              "a config with `top` fixes the counter's full scale");
static_assert(LedPwm::initialDiv16
                == (static_cast<std::uint64_t>(HW::clockSpeedValue) * 16)
                     / (static_cast<std::uint64_t>(HW::LedPwmConfig::top + 1)
                        * HW::LedPwmConfig::frequency),
              "the 8.4 divider is clk_sys * 16 / ((top + 1) * frequency)");

// The search's result: TOP above minTop, and the frequency exact.
static_assert(Tone::minTop == HW::TonePwmConfig::minTop,
              "a given minTop reaches the driver");
static_assert(Tone::initialTop >= Tone::minTop,
              "the TOP found respects minTop");
static_assert(Kvasir::PWM::calcFrequency<HW::clockSpeedValue>(Tone::initialDiv16,
                                                              Tone::initialTop)
                == HW::TonePwmConfig::frequency,
              "the frequency is reached exactly");

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         LedPwm,
                                         Tone>;

namespace {
constexpr std::uint32_t             steps     = 200;   // per ramp direction
constexpr std::chrono::milliseconds rampTime  = 2s;    // up; the same again down
constexpr auto                      stepValue = rampTime / steps;
static_assert(stepValue * steps == rampTime,
              "the ramp divides into whole milliseconds");

// Perceived brightness is roughly the square of the duty cycle, so a linear ramp looks like
// "on almost immediately, then nothing happens". Squaring the ramp evens it out. The full
// scale is the driver's InitialTop, a compile-time value, so the whole ramp is one table in
// flash rather than a register read feeding a divide every step.
constexpr std::uint16_t gamma(std::uint32_t level) {
    return static_cast<std::uint16_t>((level * level * LedPwm::initialTop) / (steps * steps));
}

constexpr auto ramp = [] {
    std::array<std::uint16_t, steps + 1> r{};
    for(std::uint32_t level = 0; level <= steps; ++level) { r[level] = gamma(level); }
    return r;
}();
static_assert(ramp.front() == 0 && ramp.back() == LedPwm::initialTop,
              "the ramp spans off to full scale");
static_assert(ramp[steps / 2] == LedPwm::initialTop / 4,
              "gamma: half way up is a quarter of the duty");
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I("05_pwm_fade: {} Hz PWM on GPIO{}, top {}, divider {}/16, {} up and {} down",
             HW::LedPwmConfig::frequency,
             Kvasir::Io::pinNumber(HW::Pin::led{}),
             LedPwm::initialTop,
             LedPwm::initialDiv16,
             rampTime,
             rampTime);

    // The second PWM: what the compile-time search chose, a 50 % duty, and the run-time check
    // with the same minTop. 130 kHz needs a TOP below 1024 at these clocks: refused, with the
    // driver's reason logged as a warning.
    Tone::setDuty(static_cast<std::uint16_t>((Tone::initialTop + 1) / 2));
    UC_LOG_I(
      "05_pwm_fade: second PWM on GPIO{}: {} Hz from frequency + minTop {} -> top {}, "
      "divider {}/16",
      Kvasir::Io::pinNumber(HW::Pin::pwm_out{}),
      HW::TonePwmConfig::frequency,
      Tone::minTop,
      Tone::initialTop,
      Tone::initialDiv16);
    bool const valid50k  = Tone::isValidFrequency(50'000);
    bool const valid130k = Tone::isValidFrequency(130'000);
    UC_LOG_I("05_pwm_fade: run-time check with minTop {}: 50000 Hz valid {}, 130000 Hz valid {}",
             Tone::minTop,
             valid50k,
             valid130k);
    // setFrequency() returns why a run-time frequency was refused - nothing written, the tone stays at 100 kHz -
    // instead of asserting (Kvasir_SDK Runtime/Check.hpp: a value from outside is class E, the caller decides)
    if(auto const set = Tone::setFrequency(130'000); !set) {
        UC_LOG_I("05_pwm_fade: setFrequency(130000) refused ({}), the tone stays at {} Hz",
                 set.error() == Kvasir::PWM::PwmError::minTopUnreachable
                   ? std::string_view{"minTop unreachable"}
                   : std::string_view{"out of range"},
                 HW::TonePwmConfig::frequency);
    }

    HW::Every<Clock> step{stepValue};
    std::uint32_t    level = 0;
    bool             up    = true;

    while(true) {
        if(step.due()) {
            LedPwm::setDuty(ramp[level]);

            if(up) {
                if(++level == steps) { up = false; }
            } else {
                if(--level == 0) {
                    up = true;
                    UC_LOG_D("one breath");
                }
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
