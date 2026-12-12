// 217_metric_units: metrics whose units come from their mp-units types, as an integer firmware sends them - a
// temperature in hundredths of a degree, a charge in mA s and in mA times one count of a 1 MHz timer, a gain in
// thousandths of 1/°C, a time in µs - and the printer showing each in the unit a person reads: °C, A·s, 1/°C, µs (the
// window's Metrics tab, the control socket's metrics stream, `kvasir_bench.py metrics`).
//
// What it shows
//   - uc_log::metric<"name"_sc, "scope"_sc>(q) of an mp-units quantity: the line carries q's number in q's own unit,
//     named by mp-units' unit_symbol at compile time - "c℃", "mA s", "(10⁻⁶ s) mA" (a scaled unit: mp-units writes
//     its magnitude in parentheses), "(10⁻³ 1/℃)", "µs"; the static_asserts below pin each
//   - the printer reads each unit (uc_log host/uc_log/printer/MetricUnit.hpp) and shows the values in the unit they
//     are read in, with the digits the unit's resolution gives: 31250 c℃ as 312.50 °C, 160000 mA s as 160.000 A·s,
//     the same charge in timer counts as 160.000000 A·s, 2500 (10⁻³ 1/℃) as 2.500 1/°C, µs stays µs
//   - a unit by hand: metric<"name", "unit", "scope">(n) - "half-cycles", a text the printer does not read, passes
//     through as it came
//   - a threshold in a unit: `kvasir_bench.py metrics ... --until 'tip >= 300 °C'`, or in another unit of the same
//     quantity ('owed >= 10000 mA s' is 10 A·s), the printer converting
//   - the numbers are simulated, the units are the point: a heat-up from 25 °C to 350 °C, 3 °C every 100 ms at 2 A,
//     then cooled at once and the next one; the line's own logging time is real
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <mp-units/framework.h>
#include <mp-units/systems/si.h>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
namespace mpu = mp_units;
namespace si  = mp_units::si;

// the units, as an integer firmware's types carry them
inline constexpr auto centiDegC = si::centi<si::degree_Celsius>;
inline constexpr auto milliAmps = si::milli<si::ampere>;
/// one count of a 1 MHz timer: the time unit of a charge counted in timer counts
inline constexpr auto timerCount = mpu::mag_ratio<1, 1'000'000> * si::second;
inline constexpr auto perDegC    = mpu::one / si::degree_Celsius;

using Centi           = mpu::quantity<centiDegC, std::int32_t>;
using MilliAmps       = mpu::quantity<milliAmps, std::int32_t>;
using MilliAmpSeconds = mpu::quantity<milliAmps * si::second, std::int64_t>;
using Charge          = mpu::quantity<milliAmps * timerCount, std::int64_t>;
using Gain            = mpu::quantity<mpu::mag_ratio<1, 1000> * perDegC, std::uint16_t>;
using Micros          = mpu::quantity<si::micro<si::second>, std::int32_t>;

/// What the log line carries as the unit (uc_log's metric with a catalog: mp-units' utf8 symbol).
template<auto U>
consteval bool symbolIs(std::string_view expected) {
    constexpr auto symbol
      = mpu::unit_symbol<mpu::unit_symbol_formatting{.char_set = mpu::character_set::utf8}>(U);
    return std::string_view{symbol.data(), symbol.size()} == expected;
}

static_assert(symbolIs<centiDegC>("c℃"));
static_assert(symbolIs<milliAmps * si::second>("mA s"));
static_assert(symbolIs<milliAmps * timerCount>("(10⁻⁶ s) mA"));
static_assert(symbolIs<mpu::mag_ratio<1,
                                      1000>
                       * perDegC>("(10⁻³ 1/℃)"));
static_assert(symbolIs<si::micro<si::second>>("µs"));

constexpr auto      period  = 100ms;
constexpr Centi     cold    = mpu::delta<centiDegC>(2500);    // 25.00 °C
constexpr Centi     hot     = mpu::delta<centiDegC>(35000);   // 350.00 °C
constexpr Centi     rise    = mpu::delta<centiDegC>(300);     // 3.00 °C a period
constexpr MilliAmps current = 2000 * milliAmps;
constexpr Gain      gain{std::uint16_t{2500}, mpu::mag_ratio<1, 1000> * perDegC};   // 2.500 1/°C

/// `period` as a quantity: the one place the loop's time leaves std::chrono, for the charge's arithmetic
constexpr auto periodQuantity
  = mpu::quantity<si::milli<si::second>, std::int32_t>{static_cast<std::int32_t>(period.count()),
                                                       si::milli<si::second>};
constexpr auto charged
  = mpu::value_cast<milliAmps * si::second, std::int64_t>(current * periodQuantity);
static_assert(charged == 200 * (milliAmps * si::second),
              "2 A for 100 ms is 200 mA s");

struct HeatUp {
    Centi           tip{cold};
    MilliAmpSeconds owed{};
    std::uint32_t   halfCycles{};
    std::uint32_t   count{1};

    /// one period: heated, or - hot - cooled at once and the next heat-up begun
    void step() {
        if(tip >= hot) {
            UC_LOG_I("heater: heat-up {} reached {}, after {} half-cycles",
                     count,
                     uc_log::metric<"reached"_sc, "heater"_sc>(tip),
                     uc_log::metric<"halfCycles"_sc, "half-cycles"_sc, "heater"_sc>(halfCycles));
            *this = HeatUp{.count = count + 1};
            return;
        }
        tip += rise;
        owed += charged;
        halfCycles += 10;   // a 50 Hz mains heater, on for the whole period
    }
};
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "217_metric_units: a heat-up from {} to {} every {}, metrics in c℃, mA s, timer counts, "
      "1/°C, µs",
      uc_log::metric<"cold"_sc, "heater"_sc>(cold),
      uc_log::metric<"hot"_sc, "heater"_sc>(hot),
      period);

    HW::Every<Clock> tick{period};
    HeatUp           heat;
    Micros           lineTime{};
    while(true) {
        if(tick.due()) {
            apply(toggle(HW::Pin::led{}));
            heat.step();
            Charge const counted
              = heat.owed;   // mA s to mA x timer counts: an integer factor, exact
            auto const before = Clock::now();
            UC_LOG_I("heater: tip {} owed {} ({} counted) gain {} line {}",
                     uc_log::metric<"tip"_sc, "heater"_sc>(heat.tip),
                     uc_log::metric<"owed"_sc, "heater"_sc>(heat.owed),
                     uc_log::metric<"charge"_sc, "heater"_sc>(counted),
                     uc_log::metric<"gain"_sc, "heater"_sc>(gain),
                     uc_log::metric<"line"_sc, "heater"_sc>(lineTime));
            // the time this line took, sent with the next: a duration that leaves std::chrono for a metric's unit
            auto const took
              = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - before);
            lineTime = Micros{static_cast<std::int32_t>(took.count()), si::micro<si::second>};
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
