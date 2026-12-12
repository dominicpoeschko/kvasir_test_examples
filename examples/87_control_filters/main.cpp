// 87_control_filters: the SDK's small control toolbox on two kinds of input - the chip's own
// temperature sensor, filtered and mapped through a table, and a simulated heater that a PID
// controller drives to a ramped setpoint, once in float and once in fixed point. The same
// simulation runs once at compile time, where a static_assert proves it converges, and once on the
// device, where the log shows it and what one update of each costs.
//
// What it shows (Kvasir_SDK kvasir/Control/)
//   - MedianOf<T, N> (Median.hpp): the median of the last N samples - a spike in the raw ADC
//     stream does not get through; median(span) for a one-off
//   - MovingAverage<T, N> and Ema<T> (Average.hpp): the mean of the last N (integral samples
//     summed exactly in 64 bits; empty until the first sample, not zero), and an exponential
//     average that works on an mp-units temperature directly
//   - interpolate<Table>(x) and UniformTable (Interpolate.hpp): a piecewise-linear table whose x
//     values are checked at compile time to increase, clamped outside its range - a fan curve here
//   - Ramp<T> (Ramp.hpp): a slew limiter, the setpoint moved at most a fixed step per update
//   - Pid<T> (Pid.hpp): output limits with anti-windup, the derivative on the measurement through a
//     filter, dt from the caller (a duration here) - no clock inside, so it runs in a constant
//     expression as well as on the core
//   - Pid<std::int32_t, std::milli, std::chrono::milliseconds>: the same controller in fixed point -
//     values in 0.01 units, gains in thousandths, tau and dt in milliseconds, dt straight from SysTick
//     ticks; integer only, rounded, saturating, 32-bit divisions in the common case
//     (wideDivisions()). Its cost line: on the Cortex-M0+ (no FPU) the integer update is the cheap
//     one, on the M33 (an FPU) the float one
//
// None of these reads a clock: one push per sample, one update per step; the loop's HW::Every is
// the time grid.
//
// Judged by the device itself: `CONTROL|DONE|...|ok=9|fail=0`.
#include "AdcChannels.hpp"
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Control/Average.hpp>
#include <kvasir/Control/Interpolate.hpp>
#include <kvasir/Control/Median.hpp>
#include <kvasir/Control/Pid.hpp>
#include <kvasir/Control/Ramp.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <limits>
#include <optional>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// The ADC with only the temperature sensor enabled (no pins).
using Adc = Kvasir::ADC::ADCBase<HW::AdcConfig<true>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Adc>;

namespace {
namespace Ctl = Kvasir::Control;

constexpr float absDiff(float a,
                        float b) {
    return a > b ? a - b : b - a;
}

// ---- the sensor side ------------------------------------------------------------------------

constexpr auto samplePeriod = 20ms;
constexpr auto reportPeriod = 1s;

// A spike in the middle of five samples is not the median: checked on the filter itself.
static_assert([] {
    Ctl::MedianOf<std::uint16_t, 5> m{};
    for(std::uint16_t const v : std::array<std::uint16_t, 5>{900, 901, 4095, 899, 902}) {
        m.push(v);
    }
    return m.value() == std::optional<std::uint16_t>{901};
}());

// An empty average is empty, not zero; a partly filled one averages what it has.
static_assert([] {
    Ctl::MovingAverage<std::uint16_t, 16> a{};
    bool const                            empty = !a.average().has_value();
    a.push(10);
    a.push(20);
    return empty && a.average() == std::optional<std::uint16_t>{15};
}());

// A fan duty (per mille) over the die temperature (tenths of a degree): off below 30.0 C, full
// from 60.0 C, steeper between 40 and 60.
inline constexpr std::array<Ctl::Point<std::int32_t, std::int32_t>, 3> fanCurve{
  {{300, 0}, {400, 200}, {600, 1000}}
};
static_assert(Ctl::interpolate<fanCurve>(250) == 0,
              "clamped below the table");
static_assert(Ctl::interpolate<fanCurve>(350) == 100);
static_assert(Ctl::interpolate<fanCurve>(500) == 600);
static_assert(Ctl::interpolate<fanCurve>(900) == 1000,
              "clamped above the table");

// The same kind of curve on an even grid (no search: an index): 0..60 C in 10 C steps.
inline constexpr Ctl::UniformTable<float, 7> fanGrid{
  0.0f,
  10.0f,
  {0.0f, 0.0f, 0.0f, 0.0f, 200.0f, 600.0f, 1000.0f}
};
static_assert(absDiff(fanGrid(45.0f),
                      400.0f)
              < 0.001f);

// ---- the controller side ----------------------------------------------------------------------
//
// A heater on a block of metal, as one first-order lag: dT/dt = (Gain * u - (T - Ambient)) / Lag.
// Invented numbers, not fitted to anything - it is here to give the PID something to drive. In
// degrees Celsius as plain floats: the plant is three lines of it, and each controller drives a
// copy of its own.
constexpr float ambient = 25.0f;   // C
constexpr float gain    = 0.8f;    // C of steady-state rise per percent of heater
constexpr float lagS    = 4.0f;    // s
constexpr auto  step    = 10ms;    // the simulation's and the controller's dt
constexpr float stepS   = std::chrono::duration<float>{step}.count();

constexpr float setpointEnd   = 60.0f;   // C
constexpr float rampPerSecond = 5.0f;    // C/s the setpoint may move
constexpr auto  simulateFor   = 30s;
constexpr auto  steps         = static_cast<std::uint32_t>(simulateFor / step);

// The ramp limits the setpoint's slope; the PID's integral covers the steady-state heat loss.
inline constexpr Ctl::PidGains<float> gains{.kp     = 8.0f,
                                            .ki     = 2.0f,
                                            .kd     = 0.1f,
                                            .tau    = 0.05f,
                                            .outMin = 0.0f,
                                            .outMax = 100.0f};

// The same controller in fixed point: temperatures in 0.01 C, the heater in 0.01 % (0..10000), the
// gains in thousandths (kp 8 % per C stays 8000: the 0.01 of input and output cancel), tau and dt in
// milliseconds. Its dt comes as the SysTick clock gives it, `now - last` in processor-clock ticks,
// and the Pid converts it (a shift and a 32-bit division).
using FixedPid = Ctl::Pid<std::int32_t, std::milli, std::chrono::milliseconds>;
inline constexpr FixedPid::Gains fixedGains{.kp     = 8000,
                                            .ki     = 2000,
                                            .kd     = 100,
                                            .tau    = 50,
                                            .outMin = 0,
                                            .outMax = 10000};
constexpr auto                   tickStep = std::chrono::duration_cast<Clock::duration>(step);
static_assert(tickStep == step,
              "a whole number of ticks");

// The integer loop's sensor: 0.01 C, rounded (temperatures here are positive).
constexpr std::int32_t centi(float c) {
    float const scaled = c * 100.0f;
    auto const  whole  = static_cast<std::int32_t>(scaled);
    return scaled - static_cast<float>(whole) >= 0.5f ? whole + 1 : whole;
}

struct Loop {
    float temperature;      // C, at the end
    float worstAfterRamp;   // C, the largest |error| once the ramp has arrived plus 5 s
};

struct SimResult {
    float setpoint;   // C, at the end
    Loop  floating;   // Pid<float>
    Loop  fixed;      // FixedPid, on a plant of its own
};

// The whole closed loop, both controllers side by side; `onStep(step, setpoint, temperature,
// heater, fixedTemperature, fixedHeater)` sees every step.
template<typename OnStep>
constexpr SimResult simulate(OnStep&& onStep) {
    Ctl::Pid<float>         pid{gains};
    FixedPid                fixedPid{fixedGains};
    Ctl::Ramp<float>        setpoint{rampPerSecond * stepS, rampPerSecond * stepS, ambient};
    constexpr std::int32_t  centiPerStep = 5;   // rampPerSecond * stepS in 0.01 C, exactly
    Ctl::Ramp<std::int32_t> fixedSetpoint{centiPerStep, centiPerStep, centi(ambient)};
    setpoint.setTarget(setpointEnd);
    fixedSetpoint.setTarget(centi(setpointEnd));
    float         t          = ambient;
    float         tf         = ambient;
    float         worst      = 0.0f;
    float         worstFixed = 0.0f;
    std::uint32_t arrived    = 0;
    for(std::uint32_t i = 0; i < steps; ++i) {
        float const        sp  = setpoint.step();
        std::int32_t const spf = fixedSetpoint.step();
        float const        u   = pid.update(sp, t, step);
        std::int32_t const uf  = fixedPid.update(spf, centi(tf), tickStep);
        t += (gain * u - (t - ambient)) / lagS * stepS;
        tf += (gain * (static_cast<float>(uf) / 100.0f) - (tf - ambient)) / lagS * stepS;
        onStep(i, sp, t, u, tf, uf);
        if(setpoint.reached() && arrived == 0) { arrived = i; }
        if(arrived != 0 && i > arrived + 500) {
            worst      = std::max(worst, absDiff(t, sp));
            worstFixed = std::max(worstFixed, absDiff(tf, sp));
        }
    }
    return {
      setpoint.value(),
      { t,      worst},
      {tf, worstFixed}
    };
}

// The proof the device repeats: within a tenth of a degree from 5 s after the ramp to the end, for
// both; and the two controllers end within 0.02 C of each other.
constexpr auto  proof = simulate([](std::uint32_t, float, float, float, float, std::int32_t) {});
constexpr float tolerance = 0.1f;
static_assert(absDiff(proof.setpoint,
                      setpointEnd)
                < 0.001f,
              "the ramp lands on its target");
static_assert(proof.floating.worstAfterRamp < tolerance,
              "the simulated loop settles");
static_assert(proof.fixed.worstAfterRamp < tolerance,
              "the fixed-point loop settles too");
static_assert(absDiff(proof.floating.temperature,
                      proof.fixed.temperature)
                < 0.02f,
              "float and fixed point end together");

// ---- what one update costs ----
//
// The fastest of three runs of costCalls updates, the same loop without the update taken off.
// SysTick counts the processor clock, so a tick is a cycle (108_runtime_cost). The inputs come
// through volatiles and dt from a run-time tick count, as `now - last` gives it: nothing folds.
constexpr std::uint32_t costCalls = 256;

std::int64_t volatile dtTicks{tickStep.count()};
float volatile floatSetpoint{60.0f};
std::int32_t volatile centiSetpoint{6000};
float volatile sinkFloat{};
std::int32_t volatile sinkInt{};

void pause(Clock::duration time) {
    auto const end = Clock::now() + time;
    while(Clock::now() < end) {}
}

template<typename F>
[[gnu::noinline]] std::uint32_t ticksFor(F const& f) {
    auto const start = Clock::now();
    for(std::uint32_t i{}; i != costCalls; ++i) { f(i); }
    return static_cast<std::uint32_t>((Clock::now() - start).count());
}

template<typename F>
std::uint32_t fastest(F const& f) {
    std::uint32_t best{std::numeric_limits<std::uint32_t>::max()};
    for(std::uint32_t run{}; run != 3; ++run) {
        pause(10ms);   // the log printer empties the RTT buffer meanwhile
        best = std::min(best, ticksFor(f));
    }
    return best;
}

struct Cost {
    std::uint32_t floatTenths;   // cycles per update, in tenths
    std::uint32_t fixedTenths;
    std::uint32_t wideDivisions;   // of the integer updates, over one more run
};

Cost measureCost() {
    // measurements around the setpoint, so P, I and D all work and nothing saturates
    std::array<float, 16>        floatInputs{};
    std::array<std::int32_t, 16> centiInputs{};
    for(std::size_t k = 0; k < floatInputs.size(); ++k) {
        centiInputs[k] = 5990 + 2 * static_cast<std::int32_t>(k);
        floatInputs[k] = static_cast<float>(centiInputs[k]) / 100.0f;
    }
    Ctl::Pid<float> floatPid{gains};
    FixedPid        fixedPid{fixedGains};
    auto const      base      = fastest([&](std::uint32_t i) {
        sinkInt = centiInputs[i & 15U] + centiSetpoint + static_cast<std::int32_t>(dtTicks);
    });
    auto const      withFloat = fastest([&](std::uint32_t i) {
        sinkFloat = floatPid.update(floatSetpoint, floatInputs[i & 15U], Clock::duration{dtTicks});
    });
    auto const      withFixed = fastest([&](std::uint32_t i) {
        sinkInt = fixedPid.update(centiSetpoint, centiInputs[i & 15U], Clock::duration{dtTicks});
    });
    std::uint32_t   wide{};
    for(std::uint32_t i{}; i != costCalls; ++i) {
        sinkInt = fixedPid.update(centiSetpoint, centiInputs[i & 15U], Clock::duration{dtTicks});
        wide += fixedPid.wideDivisions();
    }
    auto const tenths
      = [&](std::uint32_t with) { return with > base ? ((with - base) * 10U) / costCalls : 0U; };
    return {tenths(withFloat), tenths(withFixed), wide};
}

}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "87_control_filters: the die temperature every {} through a median of 5 and an "
      "average of 16; a PID on a simulated heater, float and fixed point, {} in {} steps",
      samplePeriod,
      simulateFor,
      steps);

    std::uint32_t ok    = 0;
    std::uint32_t fail  = 0;
    auto const    check = [&](bool good, std::string_view what) {
        if(good) {
            ++ok;
        } else {
            ++fail;
            UC_LOG_E("CONTROL|FAIL|{}", what);
        }
    };

    // ---- the PID on the simulated heater, on the device ----
    // A line every 2 s of simulated time: the setpoint ramps up at RampPerSecond, the temperature
    // follows, the heater saturates at 100 % while it catches up - float, then fixed point.
    constexpr std::uint32_t logEvery = 200;
    auto const              onDevice
      = simulate([](std::uint32_t i, float sp, float t, float u, float tf, std::int32_t uf) {
            if(i % logEvery == logEvery - 1) {
                UC_LOG_I(
                  "CONTROL|PID|t={}|setpoint={:.2f} C|float {:.2f} C, heater {:.1f} %|integer "
                  "{:.2f} C, heater {}.{:02} %",
                  std::chrono::duration_cast<std::chrono::milliseconds>(step * (i + 1)),
                  sp,
                  t,
                  u,
                  tf,
                  uf / 100,
                  uf % 100);
            }
        });
    UC_LOG_I(
      "CONTROL|PID|end {:.3f} C for {:.1f} C, worst error after the ramp {:.3f} C (compile "
      "time: {:.3f} C, {:.3f} C)",
      onDevice.floating.temperature,
      onDevice.setpoint,
      onDevice.floating.worstAfterRamp,
      proof.floating.temperature,
      proof.floating.worstAfterRamp);
    UC_LOG_I(
      "CONTROL|PID|integer end {:.3f} C, worst error after the ramp {:.3f} C (compile time: "
      "{:.3f} C, {:.3f} C)",
      onDevice.fixed.temperature,
      onDevice.fixed.worstAfterRamp,
      proof.fixed.temperature,
      proof.fixed.worstAfterRamp);
    check(onDevice.floating.worstAfterRamp < tolerance, "the loop settled on the device");
    // float on the device (the M33's FPU, the M0+'s library) against the compiler's float: the
    // same IEEE single precision, a contraction into a fused multiply-add is the most they differ
    check(absDiff(onDevice.floating.temperature, proof.floating.temperature) < 0.001f,
          "the device's run matches the compile-time one");
    check(onDevice.fixed.worstAfterRamp < tolerance, "the fixed-point loop settled on the device");
    // the integer controller is exact on every core; its plant is float, as above
    check(absDiff(onDevice.fixed.temperature, proof.fixed.temperature) < 0.001f,
          "the fixed-point run matches the compile-time one");
    check(absDiff(onDevice.fixed.temperature, onDevice.floating.temperature) < 0.02f,
          "float and fixed point end together");

    // ---- one update's cost, dt from the SysTick clock ----
    auto const cost = measureCost();
    UC_LOG_I(
      "CONTROL|COST|one update, dt as SysTick ticks: float {}.{} cycles, integer {}.{} "
      "cycles, {} 64-bit divisions in {} integer updates",
      cost.floatTenths / 10U,
      cost.floatTenths % 10U,
      cost.fixedTenths / 10U,
      cost.fixedTenths % 10U,
      cost.wideDivisions,
      costCalls);
    check(cost.wideDivisions == 0, "the integer updates stayed in 32-bit divisions");

    // ---- the sensor ----
    Ctl::MedianOf<std::uint16_t, 5>       median{};
    Ctl::MovingAverage<std::uint16_t, 16> average{};
    Ctl::Ema<HW::Celsius>                 smooth{0.05f};

    HW::Every<Clock>        sample{samplePeriod};
    HW::Every<Clock>        report{reportPeriod, Clock::now() + reportPeriod};
    std::uint32_t           reports      = 0;
    std::uint32_t           failures     = 0;
    std::uint16_t           lowest       = HW::Adc::maxCount;
    std::uint16_t           highest      = 0;
    constexpr std::uint32_t reportsValue = 3;

    while(true) {
        if(sample.due()) {
            auto const raw = Adc::tryReadOnce<HW::Adc::tempChannel>();
            if(!raw) {
                ++failures;
            } else {
                median.push(*raw);
                if(auto const m = median.value()) {
                    average.push(*m);
                    smooth.push(HW::Adc::toCelsius(*m));
                }
                lowest  = std::min(lowest, *raw);
                highest = std::max(highest, *raw);
            }
        }

        if(report.due() && reports < reportsValue) {
            ++reports;
            apply(toggle(HW::Pin::led{}));
            auto const mean = average.average();
            auto const ema  = smooth.value();
            if(!mean || !ema) {
                UC_LOG_W("CONTROL|SENSOR|no filtered value yet ({} failed conversions)", failures);
            } else {
                auto const deci = HW::Adc::toDeciCelsius(*mean);
                UC_LOG_I(
                  "CONTROL|SENSOR|raw {}..{}|median+average {} = {:.2f} C|ema {:.2f} C|fan "
                  "{} per mille (table), {:.0f} (grid)",
                  lowest,
                  highest,
                  *mean,
                  HW::Adc::toCelsius(*mean).numerical_value_in(HW::si::degree_Celsius),
                  ema->numerical_value_in(HW::si::degree_Celsius),
                  Ctl::interpolate<fanCurve>(deci),
                  fanGrid(static_cast<float>(deci) / 10.0f));
            }
            lowest  = HW::Adc::maxCount;
            highest = 0;

            if(reports == reportsValue) {
                // A die between -20 C and 100 C, after filtering: the sensor and the filters work.
                auto const c = mean ? HW::Adc::toDeciCelsius(*mean) : -10000;
                check(mean.has_value() && c > -200 && c < 1000, "a plausible filtered temperature");
                check(failures == 0, "every conversion arrived");
                check(ema.has_value()
                        && absDiff(ema->numerical_value_in(HW::si::degree_Celsius),
                                   static_cast<float>(c) / 10.0f)
                             < 3.0f,
                      "the EMA agrees with the moving average within 3 C");
                UC_LOG_I(
                  "CONTROL|DONE|pid_end={:.3f}|pid_worst={:.3f}|int_end={:.3f}|int_worst={:.3f}|"
                  "temp_deci={}|ok={}|fail={}",
                  onDevice.floating.temperature,
                  onDevice.floating.worstAfterRamp,
                  onDevice.fixed.temperature,
                  onDevice.fixed.worstAfterRamp,
                  c,
                  ok,
                  fail);
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
