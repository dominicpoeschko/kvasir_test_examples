// 54_spi_bme280: two SPI sensors on one bus, each with its own chip select: a Bosch BME280
// (temperature, pressure, humidity) and an InvenSense MPU-9250 (accelerometer, gyro). The
// drivers take turns on the bus frame by frame; each is brought up, identified and read at
// its own rate, and one that is not there is asked again once a second without disturbing the
// other. pico-examples' spi/bme280_spi and spi/mpu9250_spi.
//
// What it shows
//   - Kvasir::SPI::Device<Master, Clock, Chip, Cs> (kvasir_devices/.../SPI/Device.hpp): the I2C
//     chip-description engine on an SPI bus - Identity checked first, Init, read groups, bring-up
//     again after faults - over a queued master that owns CS, mode and clock per request
//   - Kvasir::SPI::Chips::Bme280 is the I2C BME280 description plus its SPI mode and clock;
//     Kvasir::SPI::Chips::Mpu9250 a description of its own (kvasir_devices/.../SPI/chips/)
//   - the bus and its DMA channels as one HW::SpiStack (common/Buses.hpp): the rate and the
//     mode at the `using` line, the pins the board's
//   - two chip selects, one SPI: the application's PinConfig owns both as outputs, high
//   - the accelerometer's readings as mp-units quantities (common/Units.hpp), and the
//     "upside down" threshold as one too: half of standard gravity, compared in the type
//     system, not a raw count
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Devices/SPI/chips/Bme280.hpp>
#include <kvasir/Devices/SPI/chips/Mpu9250.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

namespace HW {
// The two chip selects are plain outputs, idle high; the bus pins are the SPI driver's.
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeOutput(Pin::led{}),
                                                   makeOutputInitHigh(Pin::spi_cs{}),
                                                   makeOutputInitHigh(Pin::spi_cs2{}));
};
}   // namespace HW

using Clock = HW::SystickClock;

// At most 1 MHz on the bus; each description asks for its own mode and ceiling: the BME280 mode 0
// up to 10 MHz, the MPU-9250 mode 0 at 1 MHz (every register; 20 MHz is for its data registers
// only), so both run at 1 MHz here, and the master never rewrites the clock polarity between them.
using Bus     = HW::SpiStack<1'000'000, Kvasir::Hal::ClockMode::mode0>;
using Dma     = Bus::Dma;
using Spi     = Bus::Queued;
using Weather = Kvasir::SPI::Device<Spi,
                                    Clock,
                                    Kvasir::SPI::Chips::Bme280,
                                    HW::Pin::spi_cs>;   // Chips::Bmp280 for the pressure-only part
using Imu     = Kvasir::SPI::Device<Spi, Clock, Kvasir::SPI::Chips::Mpu9250, HW::Pin::spi_cs2>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         Dma,
                                         Spi>;

namespace {
constexpr auto logPeriod = 1s;

// The LED says "upside down, more or less": the z axis reads less than half of g.
constexpr auto upsideDownBelow = 0.5F * HW::standardGravity;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("54_spi_bme280: {} on CS GPIO{}, {} on CS GPIO{}, SPI{} at {} Hz",
             Weather::Chip::name,
             Kvasir::Io::pinNumber(HW::Pin::spi_cs{}),
             Imu::Chip::name,
             Kvasir::Io::pinNumber(HW::Pin::spi_cs2{}),
             Bus::SpiConfig::instance,
             Bus::SpiConfig::baudRate);

    Weather weather{};
    Imu     imu{};

    // The first status line one period in: both drivers need that long to bring their chip
    // up and take a sample.
    HW::Every<Clock>               log{logPeriod, Clock::now() + logPeriod};
    [[maybe_unused]] std::uint32_t lastImu = 0;

    while(true) {
        Spi::turn();
        weather.turn();
        imu.turn();

        if(log.due()) {
            if(weather.valid()) {
                auto const& s = weather.latest();
                // The same quantities 47 builds from the BMP280's readings, including the
                // barometric altitude out of common/Units.hpp.
                UC_LOG_I(
                  "{}: {:.2f} degC, {} ({:.1f} m), {:.1f} %RH ({} samples, {} errors)",
                  Weather::Chip::name,
                  Kvasir::Units::celsius(s.temperature),
                  s.pressure,
                  HW::altitude(s.pressure).numerical_value_in(HW::si::metre),
                  mp_units::value_cast<float>(s.humidity).numerical_value_in(HW::mpu::percent),
                  weather.samples(),
                  weather.errors());
            } else {
                UC_LOG_W("{}: {} (id {:#04x})",
                         Weather::Chip::name,
                         weather.identityMatched() ? std::string_view{"starting"}
                                                   : std::string_view{"not identified"},
                         weather.state().deviceId);
            }

            if(imu.valid()) {
                auto const& m = imu.latest();
                auto const  n = imu.samples();
                // The InvenSense scales are shared with 48_i2c_mpu6050 (common/Units.hpp).
                // The log names the units through the quantity types, not by respelling them.
                constexpr auto accelUnit = HW::MetrePerSecondSquared::unit;
                constexpr auto rateUnit  = HW::DegreePerSecond::unit;
                UC_LOG_I(
                  "{}: accel {:.2f} {:.2f} {:.2f} m/s2, gyro {:.1f} {:.1f} {:.1f} deg/s, "
                  "{:.2f} degC, {} samples/s",
                  Imu::Chip::name,
                  mp_units::value_cast<float>(m.accel[0]).numerical_value_in(accelUnit),
                  mp_units::value_cast<float>(m.accel[1]).numerical_value_in(accelUnit),
                  mp_units::value_cast<float>(m.accel[2]).numerical_value_in(accelUnit),
                  mp_units::value_cast<float>(m.gyro[0]).numerical_value_in(rateUnit),
                  mp_units::value_cast<float>(m.gyro[1]).numerical_value_in(rateUnit),
                  mp_units::value_cast<float>(m.gyro[2]).numerical_value_in(rateUnit),
                  Kvasir::Units::celsius(m.temperature),
                  n - lastImu);
                lastImu = n;
                if(mp_units::value_cast<float>(m.accel[2]) < upsideDownBelow) {
                    apply(set(HW::Pin::led{}));
                } else {
                    apply(clear(HW::Pin::led{}));
                }
            } else {
                UC_LOG_W("{}: {} (WHO_AM_I {:#04x})",
                         Imu::Chip::name,
                         imu.identityMatched() ? std::string_view{"starting"}
                                               : std::string_view{"not identified"},
                         imu.state().deviceId);
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
