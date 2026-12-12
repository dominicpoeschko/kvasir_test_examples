// 42_clock_gpout: a clock on a pin. GPOUT0 puts clk_sys / 10 (15 MHz) on the board's clock
// output pin; every five seconds the example switches the generator off and on again. Put
// a scope or a counter on the pin. pico-examples' clocks/hello_gpout.
//
// What it shows
//   - Kvasir::Clocks::Output<Pin, Source, DivInt, DivFrac16> (chip/rp_common/ClockOutput.hpp):
//     one of the four GPOUT generators as a Startup-list peripheral that owns its pin
//     (function 9); the pin says which generator, and a pin that has none is a build error
//   - the sources: clkSys, clkRef, clkUsb, clkAdc, clkPeri, the PLLs, the oscillators, the
//     two GPIN inputs; the 16.16 divider
//   - setEnabled() at run time; outputHz() is constexpr, so the log's number is a
//     compile-time fact and the "clk_sys / Div" it claims is a static_assert
#include "AssertMessage.hpp"
#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/ClockOutput.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

namespace {
constexpr unsigned divisor = 10;   // clk_sys / 10: 15 MHz at 150 MHz, 12.5 MHz on an RP2040
constexpr auto     period  = 5s;   // off, then on again
}   // namespace

using Clock    = HW::SystickClock;
using ClockOut = Kvasir::Clocks::Output<HW::Pin::clk_out, Kvasir::Clocks::Source::clkSys, divisor>;

// The driver's 16.16 arithmetic, evaluated once at build time; with an integer divider it
// has to come out as a plain division of the board's clock.
constexpr std::uint32_t outputHz
  = ClockOut::outputHz(static_cast<std::uint32_t>(HW::clockSpeedValue));
static_assert(outputHz == static_cast<std::uint32_t>(HW::clockSpeedValue) / ClockOut::divider,
              HW::msg("an integer divider is clk_sys / Div exactly; the driver computes ",
                      outputHz,
                      " Hz"));

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         ClockOut>;

int main() {
    HW::logBoardBanner();
    UC_LOG_I("42_clock_gpout: GPOUT{} on GPIO{}: clk_sys / {} = {} Hz, toggled every {}",
             ClockOut::gpout,
             ClockOut::pinNumber,
             ClockOut::divider,
             outputHz,
             period);

    // The output starts enabled; the first toggle is one period in.
    HW::Every<Clock> tick{period, Clock::now() + period};
    bool             on = true;

    while(true) {
        if(tick.due()) {
            on = !on;
            ClockOut::setEnabled(on);
            if(on) {
                apply(set(HW::Pin::led{}));
            } else {
                apply(clear(HW::Pin::led{}));
            }
            UC_LOG_I("clock output {}", on ? std::string_view{"on"} : std::string_view{"off"});
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
