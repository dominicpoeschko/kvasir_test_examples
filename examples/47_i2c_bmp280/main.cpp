// 47_i2c_bmp280: a Bosch BMP280 pressure and temperature sensor on the I2C header, read
// once a second through the I2C device engine: the chip is a *description* (its bring-up
// script, its read group, its decode with the datasheet's compensation), and one generic
// driver runs it. pico-examples' i2c/bmp280_i2c.
//
// What it shows
//   - Kvasir::I2C::Device<I2c, Clock, Chip> (kvasir_devices/src/kvasir/Devices/I2C/Device.hpp,
//     from i2c_testing): the engine with its own presence policy (19 is the smaller form), which
//     runs Chip::Init, keeps every read group at its period, and decodes into Chip::Sample
//   - the description, Chips::Bmp280 (chips/Bme280.hpp: the BME280 with humidity off):
//     reset, id check, the trimming registers into State, the compensation from the
//     datasheet's integer code
//   - the bus as HW::I2cBus (common/Buses.hpp): the board's header at 400 kHz
//   - valid(), fresh(), latest(), samples(), rejected(), identified() from the loop;
//     an absent sensor is parked and probed, and comes up when plugged in
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Bme280.hpp>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock>;

namespace Chips = Kvasir::I2C::Chips;
// 0x76 (SDO low) is the description's default; Kvasir::Engine::At<0x77> as a fourth argument
// for a breakout with SDO high.
using Sensor = Kvasir::I2C::Device<I2c, Clock, Chips::Bmp280>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace { constexpr auto statusPeriod = 5s; }   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("47_i2c_bmp280: {} at {:#04x} on I2C{}, every {}",
             Sensor::Chip::name,
             Sensor::address,
             HW::Board::i2cInstance,
             Chips::Bmp280::Measurement::period);

    Sensor sensor{};

    // The first status line one period in: the sensor needs that long to come up.
    HW::Every<Clock> status{statusPeriod, Clock::now() + statusPeriod};

    while(true) {
        I2c::turn();
        sensor.turn();

        if(sensor.fresh()) {
            auto const& s = sensor.latest();
            apply(toggle(HW::Pin::led{}));
            // The description reports quantities: the temperature and the pressure are the
            // device package's integral Kvasir::Units types, which remote_fmt prints with
            // their unit (the "{}" below is the package's pascal, not an mp-units float),
            // and the barometric formula in common/Units.hpp takes that pascal directly, so
            // it cannot be handed a temperature or a raw count by mistake.
            UC_LOG_I("{:.2f} degC, {} ({:.1f} m above sea level)",
                     Kvasir::Units::celsius(s.temperature),
                     s.pressure,
                     HW::altitude(s.pressure).numerical_value_in(HW::si::metre));
        }

        if(status.due()) {
            if(!sensor.valid()) {
                UC_LOG_W("no sample: {}, identified {} (id {:#04x}), {} errors",
                         sensor.link(),
                         sensor.identified(),
                         sensor.state().deviceId,
                         sensor.errors());
            } else {
                UC_LOG_D("{} samples, {} rejected, {} errors",
                         sensor.samples(),
                         sensor.rejected(),
                         sensor.errors());
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
