// 06_adc: one-shot conversions of A0 and the chip's temperature sensor, twice a second, the
// Kvasir take on pico-examples' adc/hello_adc and adc/onboard_temperature.
//
// What it shows
//   - Kvasir::ADC::ADCBase<Config>: which pins, the sample clock, the temperature sensor
//   - a polled conversion with tryReadOnce<Channel>(): the channel is a compile-time fact -
//     the pin's channel from channelOf(Pin::a0{}), the sensor's from TempChannel (4 on the
//     RP2040 / RP2350A, 8 on the RP2350B) - and a channel the config did not enable is a
//     build error. The result is an optional: nullopt when the READY poll ran out (an ADC
//     that is off or wedged), where readOnce<Channel>() would hand back the stale RESULT.
//     The sibling behaviours ADCDmaBehavior (free-running into ping-pong buffers) and
//     ADCIsrBehavior (a callback per sample) build on the same base and config
//   - converting the 12-bit result to volts and to degrees (RP2350 datasheet 12.4.6), in
//     mp-units quantities: common/Units.hpp holds the reference voltage and the sensor's
//     slope, so the arithmetic is dimension-checked and the unit reaches the log line from
//     the conversion, not from a comment
//
// Leave A0 open and it floats around mid-scale; tie it to GND or 3V3 to see 0 / 4095.
#include "AdcChannels.hpp"
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// The ADC block on A0 with the temperature sensor enabled (common/Buses.hpp). The ADC runs
// from clk_adc, 48 MHz off the USB PLL; a conversion takes 96 of those cycles. The config's
// `sampleRate` and `isrPriority` are inert for readOnce() / tryReadOnce(): they exist for
// the free-running ADCDmaBehavior / ADCIsrBehavior, which share the config. A0 is switched
// to analog by the driver, so it is not in a PinConfig; the LED is LedPinConfig's.
using Adc = Kvasir::ADC::ADCBase<HW::AdcConfig<true, HW::Pin::a0>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Adc>;

namespace {
// The two channels, from the chip package rather than from a number: A0's from its pin, the
// sensor's from the chip variant (it moves on the RP2350B, whose GPIO40..47 take 0..7).
constexpr auto a0Channel   = HW::Adc::channelOf(HW::Pin::a0{});
constexpr auto tempChannel = HW::Adc::tempChannel;

constexpr auto period = 500ms;

using HW::Adc::toCelsius;
using HW::Adc::toVolts;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "06_adc: A0 (GPIO{}, channel {}) and the temperature sensor (channel {}), one "
      "conversion each per {}",
      Kvasir::Io::pinNumber(HW::Pin::a0{}),
      a0Channel,
      tempChannel,
      period);

    HW::Every<Clock> tick{period};

    while(true) {
        if(tick.due()) {
            apply(toggle(HW::Pin::led{}));

            // tryReadOnce<Channel>() selects the channel, starts one conversion and waits the
            // ~2 us it takes; nullopt means the READY poll ran out and there is no fresh
            // result. Twelve bits: 0 is GND, 4095 is the ADC's 3.3 V reference.
            std::optional<std::uint16_t> const a0   = Adc::tryReadOnce<a0Channel>();
            std::optional<std::uint16_t> const temp = Adc::tryReadOnce<tempChannel>();

            if(!a0 || !temp) {
                UC_LOG_W("no conversion: A0 {}, temperature {}", a0.has_value(), temp.has_value());
                continue;
            }

            // The quantity's unit is named once, here, where the number leaves the type
            // system for the log's format string.
            UC_LOG_I("A0 {:4} = {:.3f} V | temperature raw {:4} = {:.1f} C",
                     *a0,
                     toVolts(*a0).numerical_value_in(HW::si::volt),
                     *temp,
                     toCelsius(*temp).numerical_value_in(HW::si::degree_Celsius));
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
