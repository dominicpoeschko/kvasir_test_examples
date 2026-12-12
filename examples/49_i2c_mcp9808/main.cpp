// 49_i2c_mcp9808: a Microchip MCP9808 precision temperature sensor with its alert limits.
// The engine brings the chip up and reads it four times a second; the loop sets the
// upper / lower / critical limits through a write group and shows the three comparison
// flags the chip returns with every reading. pico-examples' i2c/mcp9808_i2c.
//
// What it shows
//   - Chips::Mcp9808 (kvasir_devices/.../I2C/chips/Mcp9808.hpp): manufacturer and device
//     id checked in setup(), 0.0625 degC resolution, the temperature register's alert bits
//   - a write group: Mcp9808::Limits with three items (upper, lower, critical), set<W>(item,
//     value) from the loop, written by the engine on its next free turn; pending() and
//     writes<W>() to see it go out
//   - the limits move with the temperature: upper is set two degrees above the first
//     reading, so warming the sensor with a finger raises the aboveUpper flag and the LED
//   - presence from the loop: when the sensor is parked as absent the window is disarmed,
//     and the first reading after it comes back sets a fresh one
//   - the bus as HW::I2cBus (common/Buses.hpp)
#include "Board.hpp"
#include "Buses.hpp"
#include "Units.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Mcp9808.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock>;

namespace Chips = Kvasir::I2C::Chips;
using Sensor    = Kvasir::I2C::Device<I2c, Clock, Chips::Mcp9808>;   // 0x18; At<0x19>.. with A0..A2

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace {
// The chip is read every Temperature::Period; the log shows one reading in LogEvery. The
// count between lines is derived from the two lengths, and it has to come out whole: a
// period that does not divide the second would silently log at some other rate.
constexpr auto logEvery       = 1s;
constexpr auto readingsPerLog = logEvery / Chips::Mcp9808::Temperature::period;
static_assert(readingsPerLog * Chips::Mcp9808::Temperature::period == logEvery,
              "the log interval must be a whole number of readings");

// The alert window around the first reading, and the critical limit above it.
constexpr auto windowHalfWidth = HW::mpu::delta<HW::si::kelvin>(2);
constexpr auto criticalAbove   = HW::mpu::delta<HW::si::kelvin>(10);
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("49_i2c_mcp9808: {} at {:#04x} on I2C{}, read every {}, logged every {}",
             Sensor::Chip::name,
             Sensor::address,
             HW::Board::i2cInstance,
             Chips::Mcp9808::Temperature::period,
             logEvery);

    Sensor sensor{};

    using Limits = Chips::Mcp9808::Limits;

    bool          limitsSet = false;
    std::uint16_t limitsFor = 0;   // the bring-up the window was set in
    std::uint32_t reading   = 0;

    while(true) {
        I2c::turn();
        sensor.turn();

        // A sensor brought up again -- unplugged and back, or reset after faults -- gets a new
        // window. The engine would replay the last limits after the bring-up, but they belong
        // to the old first reading; disarming here makes the first reading since set its own.
        if(sensor.broughtUp(limitsFor)) { limitsSet = false; }

        if(sensor.fresh()) {
            auto const& t = sensor.latest();
            ++reading;

            // The first reading sets the window: two degrees above and below it, critical
            // ten above. Three items of one write group; the engine writes them in turn.
            if(!limitsSet) {
                limitsSet = true;
                // The reading is already a temperature and the write group already takes one,
                // so there is no unit to strip off and put back on: the window is arithmetic.
                auto const measured = t.temperature;
                auto const upper    = measured + windowHalfWidth;
                auto const lower    = measured - windowHalfWidth;
                auto const critical = measured + criticalAbove;

                sensor.set<Limits>(Chips::Mcp9808::high, upper);
                sensor.set<Limits>(Chips::Mcp9808::low, lower);
                sensor.set<Limits>(Chips::Mcp9808::critical, critical);
                UC_LOG_I("limits: upper {:.2f}, lower {:.2f}, critical {:.2f} degC",
                         Kvasir::Units::celsius(upper),
                         Kvasir::Units::celsius(lower),
                         Kvasir::Units::celsius(critical));
            }

            if(t.aboveUpper || t.belowLower) {
                apply(set(HW::Pin::led{}));
            } else {
                apply(clear(HW::Pin::led{}));
            }

            if(reading % readingsPerLog == 0) {
                // The quantity prints itself: remote_fmt puts its unit symbol in the string
                // catalog and the spec reaches the number, so "{}" is "2350 c`C" and the
                // conversion to a float below is the one the reader wants, not one the log
                // needs.
                UC_LOG_I("raw {} | {:.2f} degC{}{}{} ({} limit writes, {} pending)",
                         t.temperature,
                         Kvasir::Units::celsius(t.temperature),
                         t.aboveCritical ? std::string_view{" CRITICAL"} : std::string_view{""},
                         t.aboveUpper ? std::string_view{" above upper"} : std::string_view{""},
                         t.belowLower ? std::string_view{" below lower"} : std::string_view{""},
                         sensor.writes<Limits>(),
                         sensor.pending());
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
