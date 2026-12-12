// 48_i2c_mpu6050: an InvenSense MPU-6050 accelerometer / gyroscope on the I2C header, sampled
// fifty times a second by the I2C device engine; the loop logs the raw axes, the tilt the
// accelerometer implies and the temperature once a second. pico-examples' i2c/mpu6050_i2c.
//
// What it shows
//   - Chips::Mpu6050 (kvasir_devices/.../I2C/chips/Mpu6050.hpp): reset, wake, WHO_AM_I,
//     sample rate and filter, the ranges; then 14 bytes every 20 ms decoded into
//     accel / temp / gyro
//   - seq() and fresh(): how many samples arrived between two turns of the log
//   - what the raw units are (16384 LSB/g, 131 LSB/(deg/s)): the scales below turn the
//     counts into real accelerations and rates with mp-units, and the tilt out of them
//   - the bus as HW::I2cBus (common/Buses.hpp); every turn of the loop runs the bus, the
//     device and the stack check, whatever the log turn decided
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Mpu6050.hpp>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock>;

namespace Chips = Kvasir::I2C::Chips;
using Imu       = Kvasir::I2C::Device<I2c, Clock, Chips::Mpu6050>;   // 0x68; At<0x69> with AD0 high

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace {
// The description reports micro-g and millidegrees a second at the ranges it configures
// (+/-2 g, +/-250 deg/s); these carry them into the float quantities the arithmetic below wants.
constexpr HW::MetrePerSecondSquared acceleration(Kvasir::Units::MicroG a) {
    return mp_units::value_cast<float>(a);
}

constexpr HW::DegreePerSecond rate(Kvasir::Units::MilliDegPerSec r) {
    return mp_units::value_cast<float>(r);
}

// The quantity types carry their units; a log site names the unit through the type rather
// than spelling m/s^2 a second time.
constexpr auto accelUnit  = HW::MetrePerSecondSquared::unit;
constexpr auto degreeUnit = HW::Degree::unit;
constexpr auto rateUnit   = HW::DegreePerSecond::unit;

constexpr auto logPeriod = 1s;
static_assert(logPeriod % Chips::Mpu6050::Motion::period == 0s,
              "a log turn is a whole number of samples");

// The LED says "tilted more than this".
constexpr auto tiltLimit = 20.0f * HW::si::degree;

// One log turn with a sample: the axes, the tilt out of gravity, the rates, and how many
// samples came since the last turn.
void logMotion(Imu const&     imu,
               std::uint32_t& lastSeq) {
    auto const& m         = imu.latest();
    auto const  seq       = imu.seq<Chips::Mpu6050::Motion>();
    auto const  perSecond = seq - lastSeq;
    lastSeq               = seq;

    // Tilt from gravity alone (fine at rest; a real IMU fuses the gyro in). The three
    // components are accelerations; atan2 takes their ratio, which is a plain number, and
    // gives an angle back.
    auto const ax = acceleration(m.accel[0]);
    auto const ay = acceleration(m.accel[1]);
    auto const az = acceleration(m.accel[2]);

    auto const ayN = ay.numerical_value_in(accelUnit);
    auto const azN = az.numerical_value_in(accelUnit);
    auto const axN = ax.numerical_value_in(accelUnit);

    HW::Degree const roll{std::atan2(ayN, azN) * HW::si::radian};
    HW::Degree const pitch{std::atan2(-axN, std::sqrt(ayN * ayN + azN * azN)) * HW::si::radian};
    if(roll > tiltLimit || roll < -tiltLimit || pitch > tiltLimit || pitch < -tiltLimit) {
        apply(set(HW::Pin::led{}));
    } else {
        apply(clear(HW::Pin::led{}));
    }

    UC_LOG_I(
      "accel {:.2f} {:.2f} {:.2f} m/s2 (roll {:.1f}, pitch {:.1f} deg), gyro {:.1f} "
      "{:.1f} {:.1f} deg/s, {:.2f} degC, {} samples/s",
      ax.numerical_value_in(accelUnit),
      ay.numerical_value_in(accelUnit),
      az.numerical_value_in(accelUnit),
      roll.numerical_value_in(degreeUnit),
      pitch.numerical_value_in(degreeUnit),
      rate(m.gyro[0]).numerical_value_in(rateUnit),
      rate(m.gyro[1]).numerical_value_in(rateUnit),
      rate(m.gyro[2]).numerical_value_in(rateUnit),
      Kvasir::Units::celsius(m.temperature),
      perSecond);
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("48_i2c_mpu6050: {} at {:#04x} on I2C{}, a sample every {}, logged every {}",
             Imu::Chip::name,
             Imu::address,
             HW::Board::i2cInstance,
             Chips::Mpu6050::Motion::period,
             logPeriod);

    Imu imu{};

    // The first log turn one period in: the chip needs that long to come up and sample.
    HW::Every<Clock> log{logPeriod, Clock::now() + logPeriod};
    std::uint32_t    lastSeq = 0;

    while(true) {
        I2c::turn();
        imu.turn();

        // No early exit from the turn: the stack check below runs every pass.
        if(log.due()) {
            if(imu.valid()) {
                logMotion(imu, lastSeq);
            } else {
                UC_LOG_W("no sample: {}, identified {} (WHO_AM_I {:#04x}), {} errors",
                         imu.link(),
                         imu.identified(),
                         imu.state().deviceId,
                         imu.errors());
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
