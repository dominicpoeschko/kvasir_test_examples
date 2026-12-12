// 32_pwm_measure_duty: one PWM slice drives a 1 kHz signal at a series of duty cycles, and a
// second slice, in counter mode, measures the duty cycle of that signal on its B pin. Jumper
// pwm_out to pwm_in. pico-examples' pwm/measure_duty_cycle.
//
// What it shows
//   - Kvasir::PWM::Counter<Pin, Config> (chip/rp_common/pwm.hpp): a slice whose counter
//     advances only while the B input is high (CountMode::level), or per edge
//     (rising / falling) - a pulse counter or a frequency counter
//   - the level mode divided by 100: the counter ticks at clk_sys / 100 while the input is
//     high, so in a 10 ms window the count over the maximum possible count is the duty cycle;
//     that maximum is a static_assert against the 16-bit counter, not a comment, and the
//     rate it is computed from is the driver's countRate - the divider the hardware really
//     runs (Div16 / 16), with DivExact asserting the config's clockDiv lost nothing
//   - count(), resetCount(), setEnabled() from the loop; the PWM on the other slice is 05's
//   - a wrong pin is a build error: only a B pin (odd GPIO) reaches the divider, and the two
//     slices must differ (the output's slice runs free, the counter's is gated); the
//     drivers' public Slice / ChannelA say which slice each pin landed on
#include "AssertMessage.hpp"
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <chip/rp_common/pwm.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <limits>

using namespace std::chrono_literals;

namespace HW {
// The signal under test: 1 kHz, top 999 so a duty is a count in 0..1000 (per mille).
struct OutPwmConfig {
    static constexpr auto clockSpeed = clockSpeedValue;
    static constexpr auto frequency  = 1'000;
    static constexpr auto top        = 999;
    static constexpr auto initDuty   = 0;
};

// The measuring slice: one count per 100 clk_sys cycles while pwm_in is high. MaxCount
// below is what a 10 ms window of 100 % duty produces, checked against the 16-bit counter.
struct DutyCounterConfig {
    static constexpr auto clockSpeed = clockSpeedValue;
    static constexpr auto mode       = Kvasir::PWM::CountMode::level;
    static constexpr auto clockDiv   = 100.0;
    static constexpr auto enabled    = false;   // the loop starts each measurement
};
}   // namespace HW

using Clock       = HW::SystickClock;
using OutPwm      = Kvasir::PWM::PWM<HW::Pin::pwm_out, HW::OutPwmConfig>;
using DutyCounter = Kvasir::PWM::Counter<HW::Pin::pwm_in, HW::DutyCounterConfig>;

// The log line says "slice N A": the output pin has to be an A pin for that to be true. Two
// pins on one slice would already be a Startup resource conflict.
static_assert(OutPwm::channelA,
              "pwm_out is a B pin: the log names the A output");
static_assert(OutPwm::slice != DutyCounter::slice,
              "the output and the counter share a slice");

// The divider register is 8.4 fixed point: a clockDiv that is not a multiple of 1/16 would
// be rounded down by the driver, and every count below would be off by the rounding.
static_assert(DutyCounter::divExact,
              HW::msg("clockDiv is not a multiple of 1/16: the hardware would run ",
                      DutyCounter::div16,
                      "/16 and the counts would not match the windows"));

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         OutPwm,
                                         DutyCounter>;

namespace {
constexpr auto window = 10ms;
constexpr auto period = 1s;

// One tick of the gated counter, as a duration. Casting the window to it is the count a
// 100 % duty cycle produces - and it stays right if Window is ever written in another
// unit, which "countRate / 1000 * Window.count()" would not.
using CounterTick = std::chrono::duration<std::uint64_t, std::ratio<1, DutyCounter::countRate>>;

constexpr std::uint32_t maxCount
  = static_cast<std::uint32_t>(std::chrono::duration_cast<CounterTick>(window).count());
static_assert(maxCount <= std::numeric_limits<std::uint16_t>::max(),
              HW::msg("a full window is ",
                      maxCount,
                      " counts, more than the 16-bit counter holds: shorten Window or raise "
                      "clockDiv"));
static_assert(maxCount <= DutyCounter::top,
              HW::msg("a full window is ",
                      maxCount,
                      " counts, past the counter's top"));

// A duty is a compare value in 0..top+1, top+1 being fully on; the log prints it as a
// per-mille figure, which is only right when top+1 is 1000.
constexpr std::uint32_t perMille = HW::OutPwmConfig::top + 1;
static_assert(perMille == 1000,
              "the log prints duties as per mille");

constexpr std::array<std::uint16_t, 5> testDuties{0, 100, 500, 900, 1000};
static_assert(std::ranges::max(testDuties) <= perMille,
              "a duty above fully on");

constexpr std::uint16_t halfOn = perMille / 2;   // the LED follows the output: on from here

// Per mille of the window the input was high.
std::uint32_t measureDutyPermille() {
    DutyCounter::resetCount();
    DutyCounter::setEnabled(true);
    Clock::delay(window);
    DutyCounter::setEnabled(false);
    return static_cast<std::uint32_t>(DutyCounter::count()) * perMille / maxCount;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "32_pwm_measure_duty: {} Hz PWM on slice {} A, counter on slice {} B (level mode, "
      "div {}), {} windows every {}",
      HW::OutPwmConfig::frequency,
      OutPwm::slice,
      DutyCounter::slice,
      HW::DutyCounterConfig::clockDiv,
      window,
      period);

    HW::Every<Clock> tick{period};
    std::size_t      which = 0;

    while(true) {
        if(tick.due()) {
            auto const duty = testDuties[which];
            which           = (which + 1) % testDuties.size();

            OutPwm::setDuty(duty);
            if(duty >= halfOn) {
                apply(set(HW::Pin::led{}));
            } else {
                apply(clear(HW::Pin::led{}));
            }

            auto const measured = measureDutyPermille();
            UC_LOG_I("output duty {}.{} %, measured {}.{} % (count {})",
                     duty / 10,
                     duty % 10,
                     measured / 10,
                     measured % 10,
                     DutyCounter::count());
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
