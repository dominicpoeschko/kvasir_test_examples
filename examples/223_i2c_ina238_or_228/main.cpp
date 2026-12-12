// 223_i2c_ina238_or_228: one power monitor description for a board that takes either of two parts at one address -
// a TI INA238 (16-bit results) or an INA228 (20-bit results in 24-bit registers), the same pinout and register map.
// Read once a second at slow, averaged conversions; the log says which part answered.
//
// What it shows
//   - Chips::Ina238Or228<Shunt, MaxCurrent, Range, Timing> (kvasir_devices Ina238.hpp): the identity takes DIEID 238h or
//     228h (DEVICE_ID mask 0xFEF0), Ina238Or228::isIna228(state) says which; one SHUNT_CAL fits both
//     (static_asserted); CONFIG.RST at every bring-up before the configuration
//   - the engine's state counts (`count(State, step)`, Engine/Device.hpp): the Power group's script reads 0x04, 0x05
//     and 0x07 at three bytes, and count() narrows them to two on an INA238 - one description, the part's own widths
//   - the ADC_CONFIG knobs in the Timing type (Ina2xxDetail::adcConfig, Ina228.hpp): busConversion, shuntConversion,
//     temperatureConversion as durations, averages as a count; a value that is no step of the part's tables does not
//     compile. `Quiet` below is FFE4h: a new average every 128 x (4120 + 4120 + 540) us
//   - DIAG_ALRT's CNVRF read first: a frame without a finished average is `unchanged`, so seq() steps once per average
//
// With no INA238 or INA228 on the I2C header the device is parked after three NAKs and probed again (19_i2c_bh1750).
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/I2CQueued.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Ina238.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = Kvasir::I2C::I2CBehaviorQueued<HW::I2cConfig<>, Clock, 4, 16>;

namespace Chips = Kvasir::I2C::Chips;
namespace Units = Kvasir::Units;

namespace HW {
/// Long conversions, 128 averages: a quiet reading of a slow rail.
struct Quiet {
    static constexpr std::chrono::microseconds busConversion{4120};
    static constexpr std::chrono::microseconds shuntConversion{4120};
    static constexpr std::chrono::microseconds temperatureConversion{540};
    static constexpr unsigned                  averages = 128;
};

static_assert(Chips::Ina2xxDetail::adcConfig<Quiet>() == 0xFFE4,
              "MODE Fh, VBUSCT 7, VSHCT 7, VTCT 4, AVG 4 (INA228 Table 7-6, INA238 Table 6-6)");
}   // namespace HW

/// A 2 mOhm shunt, 10 A full scale, the 163.84 mV range.
using Monitor      = Chips::Ina238Or228<Units::microOhm(2000),
                                        Units::milliAmp(10000),
                                        Chips::Ina238Detail::Range::mV160,
                                        HW::Quiet>;
using PowerMonitor = Kvasir::I2C::Device<I2c, Clock, Monitor>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace { constexpr auto logPeriod = 1s; }   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("223_i2c_ina238_or_228: {} at {:#04x} on I2C{}, ADC_CONFIG {:#06x}, SHUNT_CAL {}",
             Monitor::name,
             PowerMonitor::address,
             HW::Board::i2cInstance,
             Chips::Ina2xxDetail::adcConfig<HW::Quiet>(),
             Monitor::calibration);

    PowerMonitor monitor{};

    HW::Every<Clock> log{logPeriod, Clock::now() + logPeriod};
    while(true) {
        I2c::turn();
        monitor.turn();

        if(log.due()) {
            if(monitor.valid()) {
                auto const& s = monitor.latest();
                UC_LOG_I("INA|{}|bus {}|shunt {}|current {}|power {}|die {}|seq {}",
                         std::string_view{Monitor::isIna228(monitor.state()) ? "INA228" : "INA238"},
                         s.busVoltage,
                         s.shuntVoltage,
                         s.current,
                         s.power,
                         s.dieTemperature,
                         monitor.seq());
            } else {
                UC_LOG_I("INA|no reading yet: {}, {} NAKs in a row",
                         monitor.link(),
                         monitor.consecutiveNaks());
            }
            apply(toggle(HW::Pin::led{}));
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
