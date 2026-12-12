#pragma once
// Physical quantities, from mp-units (pinned at v2.5.0 by the top-level CMakeLists.txt).
//
// The split this project keeps:
//
//   - a length of time is a std::chrono duration, never a quantity and never a bare number.
//     The log backend serialises a duration with its unit attached, so "{}" prints "500us"
//     and no format string has to name the unit a second place it can go stale.
//   - anything else an example *derives* from a reading is an mp-units quantity: the volts
//     behind an ADC count, the degrees the temperature sensor's formula yields, hectopascals,
//     g, lux. The datasheet's arithmetic is then dimension-checked instead of commented, and
//     a slope in V/K cannot be multiplied by the wrong thing.
//   - a driver's configuration constant (clockSpeed, baudRate, sampleRate, frequency) stays a
//     plain integer. Those reach the chip and device packages as non-type template arguments
//     and are used in their own compile-time arithmetic; the quantity types stop at that
//     boundary.
//
// Who owns which quantity: the device package (kvasir/Devices/Quantities.hpp, `HW::Units`
// below) owns the *integral* quantities a sensor reports - milli-degrees, pascals, milli-lux,
// milli-g - and the float bridge out of them, `Units::in(sample.pressure, si::hecto<si::pascal>)`
// / `Units::celsius(sample.temperature)`. This file owns what the chip itself measures (the
// ADC's volts and the die temperature) and the *derived* float quantities an example computes
// (an altitude out of a pressure, an acceleration out of an IMU's counts), plus the one
// time-on-the-wire arithmetic that is not a driver's.
//
// Quantities do not go into a log line as themselves - remote_fmt knows std::chrono, not
// mp-units - so a log site ends in numerical_value_in(unit) and names the unit in the format
// string. That conversion is the one place a number leaves the type system, and it says which
// unit it is leaving in.
//
// Nothing here needs the chip: this file compiles on the host (tests/units_test.cpp), which
// is where its arithmetic is checked against the datasheet's numbers. The chip's ADC
// *channels* (which AINSEL the temperature sensor is, which a pin is) are in AdcChannels.hpp.
#include "AssertMessage.hpp"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/Quantities.hpp>
#include <mp-units/systems/si.h>

namespace HW {

namespace mpu = mp_units;
namespace si  = mp_units::si;

/// The device package's quantities (Kvasir::Units): what a chip description reports, and
/// the float bridge `Units::in(quantity, unit)` / `Units::celsius(temperature)`.
namespace Units = Kvasir::Units;

// The float quantity types the examples pass around. There is deliberately no Hertz here: a
// frequency in these examples is a driver's configuration constant, and those stay integers.
// Pressure and illuminance are the device package's (Units::Pascal, Units::MilliLux): a sensor
// reports them and an example only converts at the log line.
using Volt    = mpu::quantity<si::volt, float>;
using Celsius = mpu::quantity<si::degree_Celsius, float>;
// A temperature *difference* in kelvin: dividing a voltage difference by the sensor's slope
// (V/K) yields one, and mp-units keeps it apart from a Celsius reading, which is what makes
// the sensor formula below add a rise to a reference point and nothing else.
using Kelvin                = mpu::quantity<si::kelvin, float>;
using Metre                 = mpu::quantity<si::metre, float>;
using Degree                = mpu::quantity<si::degree, float>;
using MetrePerSecondSquared = mpu::quantity<si::metre / (si::second * si::second), float>;
using DegreePerSecond       = mpu::quantity<si::degree / si::second, float>;

/// Standard gravity, for turning an accelerometer's counts into an acceleration: mp-units'
/// own unit (si::standard_gravity, 9.80665 m/s^2 by definition), as a quantity in m/s^2.
inline constexpr MetrePerSecondSquared standardGravity = 1.0f * si::standard_gravity;

// ---- the RP2350's / RP2040's own ADC -----------------------------------------------------
//
// Twelve bits against the 3.3 V reference, and the on-chip temperature sensor behind its own
// channel (AdcChannels.hpp says which). The sensor's formula is RP2350 datasheet 12.4.6
// (identical on the RP2040, 4.9.5): T = 27 C - (V_be - 0.706 V) / (1.721 mV/K). A couple of
// degrees of absolute error is normal; the trend is what the sensor is good for.
//
// Every conversion takes the raw 12-bit result as the std::uint16_t the driver returns; an
// int, a float or a double is refused with a message, so a count that went through
// arithmetic first has to be cast back deliberately.
namespace Adc {

    inline constexpr auto          reference = 3.3f * si::volt;
    inline constexpr auto          fullScale = 4096.0f;   // 2^12 codes
    inline constexpr std::uint16_t maxCount  = 4095;      // the largest code

    /// A conversion result as a fraction of full scale, 0..1 (a bar graph, a percentage).
    [[nodiscard]] constexpr float fraction(std::uint16_t raw) {
        [[assume(raw <= maxCount)]];
        return static_cast<float>(raw) / fullScale;
    }

    /// The voltage a 12-bit conversion result stands for.
    [[nodiscard]] constexpr Volt toVolts(std::uint16_t raw) {
        [[assume(raw <= maxCount)]];
        return static_cast<float>(raw) * reference / fullScale;
    }

    inline constexpr auto sensorVoltageAt27C = 0.706f * si::volt;
    inline constexpr auto sensorReference    = mpu::delta<si::degree_Celsius>(27.0f);

    // Falling: the junction voltage drops as the die warms. Writing the slope as V/K is what
    // makes the division below come out in kelvin rather than in whatever the author meant.
    inline constexpr auto sensorSlope = -1.721f * si::milli<si::volt> / si::kelvin;

    /// The temperature channel's conversion result as a temperature.
    [[nodiscard]] constexpr Celsius toCelsius(std::uint16_t raw) {
        Kelvin const rise = (toVolts(raw) - sensorVoltageAt27C) / sensorSlope;
        return sensorReference + rise;
    }

    /// The same in tenths of a degree, rounded, for a reply or a page that has no float
    /// formatting (25, 29, 31): 271 is 27.1 C, -309 is -30.9 C.
    [[nodiscard]] constexpr std::int32_t toDeciCelsius(std::uint16_t raw) {
        float const deci = toCelsius(raw).numerical_value_in(si::degree_Celsius) * 10.0f;
        return static_cast<std::int32_t>(deci < 0.0f ? deci - 0.5f : deci + 0.5f);
    }

    // The refusals. An int is what a literal or an arithmetic result is; a float is a
    // voltage or a fraction that already left the raw domain.
    constexpr float fraction(int)
      = delete("fraction() takes the raw 12-bit conversion (std::uint16_t), not an int");
    constexpr float fraction(float)
      = delete("fraction() takes the raw 12-bit conversion (std::uint16_t), not a float");
    constexpr float fraction(double)
      = delete("fraction() takes the raw 12-bit conversion (std::uint16_t), not a double");
    constexpr Volt toVolts(int)
      = delete("toVolts() takes the raw 12-bit conversion (std::uint16_t), not an int");
    constexpr Volt toVolts(float)
      = delete("toVolts() takes the raw 12-bit conversion (std::uint16_t), not a float");
    constexpr Volt toVolts(double)
      = delete("toVolts() takes the raw 12-bit conversion (std::uint16_t), not a double");
    constexpr Celsius toCelsius(int)
      = delete("toCelsius() takes the raw 12-bit conversion (std::uint16_t), not an int");
    constexpr Celsius toCelsius(float)
      = delete("toCelsius() takes the raw 12-bit conversion (std::uint16_t), not a float");
    constexpr Celsius toCelsius(double)
      = delete("toCelsius() takes the raw 12-bit conversion (std::uint16_t), not a double");
    constexpr std::int32_t toDeciCelsius(int)
      = delete("toDeciCelsius() takes the raw 12-bit conversion (std::uint16_t), not an int");
    constexpr std::int32_t toDeciCelsius(float)
      = delete("toDeciCelsius() takes the raw 12-bit conversion (std::uint16_t), not a float");
    constexpr std::int32_t toDeciCelsius(double)
      = delete("toDeciCelsius() takes the raw 12-bit conversion (std::uint16_t), not a double");

    // The conversions, checked once: the ends of the scale, mid-scale exact (a power of two
    // against the reference), the sensor's 27 C point (0.706 V is code 876.3) within a
    // code's worth of it, a hotter die reading a lower voltage, and the tenths rounding on
    // both sides of zero (code 1000 is -30.9 C by the formula).
    static_assert(fraction(std::uint16_t{0}) == 0.0f,
                  "code 0 is 0 % of full scale");
    static_assert(fraction(maxCount) > 0.999f && fraction(maxCount) < 1.0f,
                  "the largest code is one LSB short of full scale");
    static_assert(toVolts(std::uint16_t{0}) == 0.0f * si::volt,
                  "code 0 is 0 V");
    static_assert(toVolts(std::uint16_t{2048}) == reference / 2.0f,
                  "mid-scale is half the reference exactly (2048 / 4096)");
    static_assert(toVolts(maxCount) > 3.29f * si::volt && toVolts(maxCount) < reference,
                  "the largest code is one LSB (0.8 mV) below the reference");
    static_assert(toCelsius(std::uint16_t{876}) > mpu::delta<si::degree_Celsius>(26.5f)
                    && toCelsius(std::uint16_t{876}) < mpu::delta<si::degree_Celsius>(27.5f),
                  "code 876 (0.706 V) is the sensor's 27 C reference point");
    static_assert(toCelsius(std::uint16_t{1000}) < toCelsius(std::uint16_t{876}),
                  "the sensor's slope is negative: a higher code is a colder die");
    static_assert(toDeciCelsius(std::uint16_t{876}) == 271,
                  msg("code 876 is 27.14 C, expected 271 tenths, got ",
                      toDeciCelsius(std::uint16_t{876})));
    static_assert(toDeciCelsius(std::uint16_t{1000}) == -309,
                  msg("code 1000 is -30.91 C, expected -309 tenths, got ",
                      toDeciCelsius(std::uint16_t{1000})));

}   // namespace Adc

// ---- the international barometric formula ------------------------------------------------
//
// Height above the standard sea level, h = H * (1 - (p / p0)^k) with the ISA's constants:
// 47 logs it next to the BMP280's pressure and 54 next to the BME280's.
inline constexpr auto  seaLevelPressure   = 101325.0f * si::pascal;
inline constexpr auto  barometricScale    = 44330.0f * si::metre;   // H: the height at p = 0
inline constexpr float barometricExponent = 0.1903f;                // k: R * L / (g * M)

namespace Detail {
    // <cmath> is not constexpr in the vendored libc++, so the power the formula needs has a
    // constant-evaluation twin: x^y = exp(y * ln(x)), both as their series in double.
    // ln through 2 * atanh((x - 1) / (x + 1)), which converges for every x > 0 and fast
    // near 1, where a pressure ratio lives; exp as its Taylor series.
    constexpr double ln(double x) {
        double const z    = (x - 1.0) / (x + 1.0);
        double const z2   = z * z;
        double       term = z;
        double       sum  = 0.0;
        for(int n = 1; n < 400; n += 2) {
            sum += term / n;
            term *= z2;
            if(term < 1e-18 && term > -1e-18) { break; }
        }
        return 2.0 * sum;
    }

    constexpr double exp(double x) {
        double term = 1.0;
        double sum  = 1.0;
        for(int n = 1; n < 80; ++n) {
            term *= x / n;
            sum += term;
        }
        return sum;
    }

    /// base^exponent for base > 0 (a ratio of pressures), usable in a constant expression.
    constexpr float pow(float base,
                        float exponent) {
        return static_cast<float>(
          exp(static_cast<double>(exponent) * ln(static_cast<double>(base))));
    }

    static_assert(pow(1.0f,
                      0.1903f)
                    == 1.0f,
                  "1 to any power is exactly 1");
    static_assert(pow(4.0f,
                      0.5f)
                      > 1.9999f
                    && pow(4.0f,
                           0.5f)
                         < 2.0001f,
                  "sqrt(4) = 2");
    static_assert(pow(0.5f,
                      2.0f)
                      > 0.24999f
                    && pow(0.5f,
                           2.0f)
                         < 0.25001f,
                  "0.5^2 = 0.25");
}   // namespace Detail

/// The altitude a pressure stands for. Takes a pressure in pascal at any representation: the
/// device package's integral `Units::Pascal` straight from a sample, or a float quantity.
template<typename Rep>
[[nodiscard]] constexpr Metre altitude(mpu::quantity<si::pascal,
                                                     Rep> p) {
    // The exponent applies to the pressure ratio, which is dimensionless by construction -
    // that is what the division checks. mp-units' own pow() is a hosted-only function, so
    // the dimensionless step goes through std::pow at run time and the series above at
    // compile time.
    float const ratio = (mpu::value_cast<float>(p) / seaLevelPressure).numerical_value_in(mpu::one);
    if consteval {
        return barometricScale * (1.0f - Detail::pow(ratio, barometricExponent));
    } else {
        return barometricScale * (1.0f - std::pow(ratio, barometricExponent));
    }
}

static_assert(altitude(seaLevelPressure) == 0.0f * si::metre,
              "sea level is 0 m exactly");
static_assert(altitude(95000.0f * si::pascal) > 539.0f * si::metre
                && altitude(95000.0f * si::pascal) < 542.0f * si::metre,
              "950 hPa is about 540 m in the standard atmosphere");
static_assert(altitude(Units::pascal(95000)) > 539.0f * si::metre
                && altitude(Units::pascal(95000)) < 542.0f * si::metre,
              "the same from a sensor's integral pascal");

// ---- time on a UART wire ------------------------------------------------------------------

/// How long `bytes` take on an 8N1 UART at `baud`: ten bits a byte (start, eight data,
/// stop), rounded up to the microsecond. What a receive window or a DMA chain wait has to
/// outlast (33, 35).
[[nodiscard]] constexpr std::chrono::microseconds uartWireTime(std::size_t   bytes,
                                                               std::uint32_t baud) {
    constexpr std::uint64_t bitsPerByte     = 1 + 8 + 1;
    constexpr std::uint64_t microsPerSecond = 1'000'000;
    auto const              bits            = static_cast<std::uint64_t>(bytes) * bitsPerByte;
    return std::chrono::microseconds{
      static_cast<std::chrono::microseconds::rep>((bits * microsPerSecond + baud - 1) / baud)};
}

static_assert(uartWireTime(64,
                           115'200)
                == std::chrono::microseconds{5556},
              msg("64 bytes at 115200 baud are 5555.6 us on the wire, expected 5556 us, got ",
                  uartWireTime(64,
                               115'200)
                    .count(),
                  " us"));
static_assert(uartWireTime(1,
                           10)
                == std::chrono::seconds{1},
              "ten bits at 10 baud take a second");
static_assert(uartWireTime(0,
                           9'600)
                == std::chrono::microseconds{0},
              "nothing takes no time");

}   // namespace HW
