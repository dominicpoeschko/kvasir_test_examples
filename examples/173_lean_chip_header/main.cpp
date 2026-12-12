// 173_lean_chip_header: an image built on the chip core alone. chip/chip.hpp (through Board.hpp) is the chip without
// its drivers; the one driver this example uses, the PWM, is included by name. The image links no kvasir_devices and
// no mp-units (add_example(... NO_DEVICES)). The LED steps through four brightness levels, one log line per step.
//
// What it shows
//   - chip/chip.hpp = the chip core: clocks, reset, Io, Startup, watchdog, reboot - no driver
//   - a driver by name: chip/rp_common/pwm.hpp (all of them at once: chip/drivers.hpp)
//   - an image without kvasir_devices on its include path (checked below at compile time)
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/pwm.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

// The image's include path has no kvasir_devices and no mp-units: the chip core does not need them.
#if __has_include(<kvasir/Devices/BusTypes.hpp>) || __has_include(<mp-units/systems/si.h>)
    #error "NO_DEVICES: kvasir_devices or mp-units is on the include path"
#endif

namespace HW {
struct PinConfig : PinConfigBase {};

struct LedPwmConfig {
    static constexpr auto clockSpeed = clockSpeedValue;   // PWM counts clk_sys
    static constexpr auto frequency  = 1'000;
    static constexpr auto top        = 999;
    static constexpr auto initDuty   = 0;
};
}   // namespace HW

using Clock  = HW::SystickClock;
using LedPwm = Kvasir::PWM::PWM<HW::Pin::led, HW::LedPwmConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         LedPwm>;

namespace {
constexpr auto                         period = 500ms;
constexpr std::array<std::uint16_t, 4> dutyValue{0, 100, 400, 999};   // of top + 1 = 1000
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "173_lean_chip_header: chip core + pwm.hpp by name, no kvasir_devices; LED on GPIO{} steps "
      "every {}",
      Kvasir::Io::pinNumber(HW::Pin::led{}),
      period);

    HW::Every<Clock> step{period};
    std::uint32_t    n = 0;
    while(true) {
        if(step.due()) {
            auto const duty = dutyValue[n % dutyValue.size()];
            LedPwm::setDuty(duty);
            UC_LOG_I("lean header: step {} duty {}/1000", n, duty);
            ++n;
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
