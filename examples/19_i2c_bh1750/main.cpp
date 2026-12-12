// 19_i2c_bh1750: the smallest I2C device on the engine, and what the engine does when the
// device is not there. A ROHM BH1750 ambient light sensor on the I2C header is brought up
// and read five times a second; every fresh sample sets the LED, and once a second the lux
// value goes to the log.
//
// What it shows
//   - Kvasir::I2C::Device<I2c, Clock, Chip, Config>: kvasir_devices' one driver for any
//     chip that is a description. Chips::Bh1750 is that description -- the power-on, reset
//     and mode opcodes, the 180 ms conversion time, the raw / 1.2 scaling, each with its
//     datasheet section -- and no state machine, because the engine owns it
//   - presence: with nothing plugged in the device is parked after three NAKs and probed
//     with its first bring-up transaction every 1, 2, 4 .. 30 s (Presence.hpp); plugging
//     the sensor in brings it up on the next probe, with nothing for the application to do
//   - a Config that only sets the address (ADDR low is 0x23, high is 0x5C)
//   - the reading is a quantity (mp-units lux) and so is the LED's threshold: the compare
//     happens inside the type system, and only the log line takes a number out of it
//   - two rates on one loop: the LED follows the sensor's own sample counter, the log line
//     an HW::Every<Clock> period (common/Periodic.hpp)
//   - the queued driver's counters (`queueFeatures.counters`, kvasir_devices BusTypes.hpp, off by
//     default): this bus turns them on, so I2c::transfers() counts the requests it accepts; a bus
//     without `queueFeatures{.counters = true}` has neither the counters nor their increments
//
// 47_i2c_bmp280 is the same shape on a register-style chip with calibration data.
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/I2CQueued.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Bh1750.hpp>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

namespace HW {
/// BH1750FVI: 0x23 with ADDR low (most breakouts), 0x5C with ADDR high.
struct Bh1750Config {
    static constexpr std::uint8_t address = 0x23;
};
}   // namespace HW

using Clock = HW::SystickClock;

// The board's I2C header with its counters turned on (off by default).

struct CountingI2cConfig : HW::I2cConfig<> {
    static constexpr Kvasir::Bus::QueueFeatures queueFeatures{.counters = true};
};

using I2c = Kvasir::I2C::I2CBehaviorQueued<CountingI2cConfig, Clock, 4, 16>;

namespace Chips   = Kvasir::I2C::Chips;
using LightSensor = Kvasir::I2C::Device<I2c, Clock, Chips::Bh1750, HW::Bh1750Config>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace {
namespace Units = Kvasir::Units;

// The LED as a crude light meter: on below this. A quantity, compared against the sensor's
// quantity; the number only leaves the type system at the log line.
constexpr auto darkBelow = Units::milliLux(10'000);
constexpr auto logPeriod = 1s;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "19_i2c_bh1750: {} at {:#04x} on I2C{}, a sample every {}, a line every {}; "
      "LED on below {} lx",
      LightSensor::Chip::name,
      LightSensor::address,
      HW::Board::i2cInstance,
      Chips::Bh1750::Light::period,
      logPeriod,
      Units::in(darkBelow, Units::si::lux));

    LightSensor sensor{};

    HW::Every<Clock> log{logPeriod, Clock::now() + logPeriod};
    std::uint32_t    followed = 0;   // the sample count the LED last acted on

    while(true) {
        I2c::turn();
        sensor.turn();   // the engine's turn: bring-up, the 200 ms read, parking, probing

        // The LED follows every fresh sample (five a second), not only the ones a log
        // line happens to see: the sensor's sample counter says when there is a new one.
        if(sensor.valid() && sensor.samples() != followed) {
            followed = sensor.samples();
            if(sensor.latest().lux() < darkBelow) {
                apply(set(HW::Pin::led{}));
            } else {
                apply(clear(HW::Pin::led{}));
            }
        }

        if(log.due()) {
            if(sensor.valid()) {
                auto const& s = sensor.latest();
                UC_LOG_I("{:.1f} lx (raw {}, {} samples, {} errors, {} I2C transfers)",
                         Units::in(s.lux(), Units::si::lux),
                         s.raw,
                         sensor.samples(),
                         sensor.errors(),
                         I2c::transfers());
            } else {
                UC_LOG_I("no reading yet: {}, {} NAKs in a row, {} I2C transfers",
                         sensor.link(),
                         sensor.consecutiveNaks(),
                         I2c::transfers());
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
