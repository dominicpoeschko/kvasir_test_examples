// A host test of common/Units.hpp and common/AssertMessage.hpp: the ADC conversions against
// the RP2350 datasheet's formula (12.4.6), the barometric altitude against the international
// formula, the UART wire time against 8N1 arithmetic. Every expected value is computed here
// in double from the formula as the datasheet writes it, not by calling the implementation
// with different spelling, so a slip in Units.hpp's constants or its constexpr power series
// shows up as a difference.
#include "Units.hpp"

#include "AssertMessage.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string_view>

namespace {

int failures = 0;

void check(bool             ok,
           std::string_view what,
           double           got,
           double           expected) {
    if(!ok) {
        ++failures;
        std::printf("FAIL %.*s: got %.6f expected %.6f\n",
                    static_cast<int>(what.size()),
                    what.data(),
                    got,
                    expected);
    }
}

// ---- the datasheet's formula, in double, independent of Units.hpp ------------------------
constexpr double Reference = 3.3;
constexpr double Codes     = 4096.0;

double datasheetVolts(unsigned raw) { return static_cast<double>(raw) * Reference / Codes; }

// T = 27 - (V_be - 0.706) / 0.001721
double datasheetCelsius(unsigned raw) { return 27.0 - (datasheetVolts(raw) - 0.706) / 0.001721; }

// h = 44330 * (1 - (p / 101325)^0.1903)
double barometric(double pascal) { return 44330.0 * (1.0 - std::pow(pascal / 101325.0, 0.1903)); }

// 8N1: ten bits a byte, rounded up to the microsecond.
long long wireMicros(unsigned bytes,
                     unsigned baud) {
    return static_cast<long long>(std::ceil(static_cast<double>(bytes) * 10.0 * 1e6 / baud));
}

void testAdc() {
    for(unsigned raw : {0U, 1U, 512U, 876U, 934U, 1000U, 2048U, 3000U, 4095U}) {
        auto const r = static_cast<std::uint16_t>(raw);

        auto const volts = HW::Adc::toVolts(r).numerical_value_in(HW::si::volt);
        check(std::fabs(volts - datasheetVolts(raw)) < 1e-6, "toVolts", volts, datasheetVolts(raw));

        auto const frac = HW::Adc::fraction(r);
        check(std::fabs(frac - raw / Codes) < 1e-7, "fraction", frac, raw / Codes);

        auto const celsius = HW::Adc::toCelsius(r).numerical_value_in(HW::si::degree_Celsius);
        check(std::fabs(celsius - datasheetCelsius(raw)) < 0.01,
              "toCelsius",
              celsius,
              datasheetCelsius(raw));

        auto const deci         = HW::Adc::toDeciCelsius(r);
        auto const expectedDeci = std::lround(datasheetCelsius(raw) * 10.0);
        check(deci == expectedDeci, "toDeciCelsius", deci, static_cast<double>(expectedDeci));
    }

    // The specific points the header's own asserts name, checked against the formula too.
    check(HW::Adc::toDeciCelsius(std::uint16_t{876}) == 271, "27.1 C at code 876", 271, 271);
    check(HW::Adc::toDeciCelsius(std::uint16_t{1000}) == -309, "-30.9 C at code 1000", -309, -309);
    check(HW::Adc::toDeciCelsius(std::uint16_t{1000}) < 0, "code 1000 is below zero", -1, -1);
}

void testAltitude() {
    // Sea level exactly, and a span of the troposphere. The float formula against the
    // double one: within a decimetre.
    for(double pascal : {101325.0, 100000.0, 95000.0, 90000.0, 80000.0, 70000.0, 50000.0, 30000.0})
    {
        auto const p = static_cast<float>(pascal) * HW::si::pascal;
        auto const h = HW::altitude(p).numerical_value_in(HW::si::metre);
        check(std::fabs(h - barometric(pascal)) < 0.1, "altitude(float)", h, barometric(pascal));

        // The integral pascal a sensor reports, through the same overload.
        auto const hi = HW::altitude(HW::Units::pascal(static_cast<std::int32_t>(pascal)))
                          .numerical_value_in(HW::si::metre);
        check(std::fabs(hi - barometric(pascal)) < 0.1, "altitude(int32)", hi, barometric(pascal));
    }

    // The constexpr twin (the series) against the run-time std::pow path at the same input:
    // the two branches of `if consteval` have to agree.
    constexpr auto compileTime
      = HW::altitude(95000.0f * HW::si::pascal).numerical_value_in(HW::si::metre);
    auto const p       = 95000.0f * HW::si::pascal;
    auto const runTime = HW::altitude(p).numerical_value_in(HW::si::metre);
    check(std::fabs(compileTime - runTime) < 0.01,
          "constexpr vs run time altitude",
          compileTime,
          runTime);
    static_assert(compileTime > 540.0f && compileTime < 541.0f, "950 hPa is 540.4 m");
    static_assert(HW::altitude(HW::seaLevelPressure).numerical_value_in(HW::si::metre) == 0.0f);
}

void testWireTime() {
    for(auto const& [bytes, baud] :
        {
          std::pair{  64U, 115'200U},
          std::pair{   1U,   9'600U},
          std::pair{ 100U,   9'600U},
          std::pair{1000U, 921'600U},
          std::pair{   0U, 115'200U},
          std::pair{   7U,       3U}
    })
    {
        auto const t = HW::uartWireTime(bytes, baud).count();
        check(t == wireMicros(bytes, baud),
              "uartWireTime",
              static_cast<double>(t),
              static_cast<double>(wireMicros(bytes, baud)));
    }
    static_assert(HW::uartWireTime(64, 115'200) == std::chrono::microseconds{5556});
}

// ---- AssertMessage.hpp: the message is the concatenation, digits and all -------------------
constexpr std::string_view view(auto const& m) { return {m.data(), m.size()}; }

static_assert(view(HW::msg("channel ",
                           3,
                           " of ",
                           8U))
              == "channel 3 of 8");
static_assert(view(HW::msg("got ",
                           -309,
                           " tenths"))
              == "got -309 tenths");
static_assert(view(HW::msg(std::string_view{"a"},
                           "b",
                           'c' == 'c'))
              == "ab1");
static_assert(view(HW::msg()).empty());
static_assert(HW::msg("x").size() == 1);
static_assert(view(HW::msg(std::uint8_t{255},
                           " ",
                           std::int8_t{-128}))
              == "255 -128");
static_assert(view(HW::msg(std::size_t{18446744073709551615ULL})) == "18446744073709551615");

void testMessage() {
    // The same at run time is not possible (consteval), which is the point: a static_assert
    // message costs nothing in the image. The checks above are the test.
}

}   // namespace

int main() {
    testAdc();
    testAltitude();
    testWireTime();
    testMessage();
    if(failures != 0) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("units_test: all checks passed\n");
    return 0;
}
