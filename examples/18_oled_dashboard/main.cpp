// 18_oled_dashboard: a small instrument on the 128 x 32 OLED. The chip temperature as a
// number, A0 as a bar gauge, the uptime, and the draw time of every frame in the log.
//
// What it shows
//   - the same display path as 17_oled_hello (common/Oled.hpp), with the ADC (06_adc,
//     common/Buses.hpp's HW::AdcConfig) feeding it
//   - gfx::widgets::hBar for a bar gauge; Sans::Line::pushFixed for a reading with decimals
//   - measuring what a frame costs: the draw time on this core, and the frame rate the bus
//     actually delivers (the driver says when it is ready for the next one)
//   - a page that keeps its state in a struct and draws from it, so the drawing has no side
//     effects and the same function could render on a host framebuffer
//   - the ADC channels as compile-time facts (channelOf(Pin::a0{}), TempChannel), the
//     temperature as an mp-units quantity all the way to the page and the log line, the
//     readings as a fraction of full scale and the uptime as a std::chrono duration
#include "AdcChannels.hpp"
#include "Board.hpp"
#include "Buses.hpp"
#include "Oled.hpp"
#include "Periodic.hpp"
#include "Units.hpp"
#include "gfx/Widgets.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock>;
using Oled  = HW::Oled<I2c, Clock>;
using Adc   = Kvasir::ADC::ADCBase<HW::AdcConfig<true, HW::Pin::a0>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c,
                                         Adc>;

namespace {
// The panel keeps a reference to the device rather than naming it, so the device is a local
// in main() like any other object; the frame is drawn straight into its page RAM.
using OledDisplay = HW::OledDisplay<Oled>;
using Sans        = HW::Sans;

// The two channels from the chip package, not from a number (the sensor's moves on the
// RP2350B); readOnce<Channel>() refuses a channel the config did not enable.
constexpr auto a0Channel   = HW::Adc::channelOf(HW::Pin::a0{});
constexpr auto tempChannel = HW::Adc::tempChannel;

// The low-pass on the temperature: single conversions are noisy by a few counts.
constexpr float filterGain = 0.1f;

constexpr auto samplePeriod = 100ms;
constexpr auto statsPeriod  = 2s;

/// The nearest integer, halves away from zero, also as a constant expression. `std::lround`
/// would pull libc's `lroundf` and its floating-point status into the image (+424 B).
[[nodiscard]] constexpr int nearest(float v) {
    return static_cast<int>(v + (v < 0.0f ? -0.5f : 0.5f));
}

static_assert(nearest(42.5f) == 43 && nearest(-42.5f) == -43 && nearest(0.49f) == 0);

/// Everything the page shows, sampled by the loop; the page only reads it. The temperature
/// stays a quantity here: the page and the log line each take the number out of it at
/// their own site, and the percentage is rounded in one place for both.
struct Readings {
    float                a0Fraction{};   // 0..1 of full scale
    HW::Celsius          celsius{};
    std::chrono::seconds uptime{};

    [[nodiscard]] int a0Percent() const { return nearest(a0Fraction * 100.0f); }
};

/// The page. Left: the temperature, large, with its unit. Right: A0 as a bar with its
/// percentage. Bottom right: the uptime.
template<typename C>
void page(C&              c,
          Readings const& r) {
    auto const on  = gfx::Mono::lit();
    auto const off = gfx::Mono::unlit();
    c.clear(off);

    Sans::Line temp{};
    temp.pushFixed(r.celsius.numerical_value_in(HW::si::degree_Celsius), 1);
    temp.push(Sans::lit<" C">);
    gfx::Text::draw(c, {0, 0}, temp, on, gfx::Anchor::topLeft());
    gfx::Text::draw(c, {0, C::height - 1}, Sans::lit<"chip">, on, gfx::Anchor::bottomLeft());

    // The gauge: a bar in a box, the percentage above it.
    constexpr gfx::Rect box{.x = 70, .y = 20, .w = 56, .h = 8};
    c.rect(box.x - 1, box.y - 1, box.w + 2, box.h + 2, on);
    gfx::widgets::hBar(c, box, r.a0Fraction, off, on);

    Sans::Line pct{};
    pct.push(Sans::lit<"A0 ">);
    pct.pushInt(r.a0Percent());
    pct.push(Sans::lit<"%">);
    gfx::Text::draw(c, {C::width - 1, 0}, pct, on, gfx::Anchor::topRight());

    Sans::Line up{};
    up.pushInt(static_cast<int>(r.uptime.count()));
    up.push(Sans::lit<"s">);
    gfx::Text::draw(c, {C::width / 2, C::height - 1}, up, on, gfx::Anchor::bottom());
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "18_oled_dashboard: temperature, A0 and uptime on the OLED, a sample every {}, "
      "stats every {}",
      samplePeriod,
      statsPeriod);

    Oled                                              oled{};
    gfx::MonoFrame<OledDisplay, gfx::MonoCrispTraits> renderer{OledDisplay{oled}};

    auto const       start = Clock::now();
    HW::Every<Clock> sample{samplePeriod, start};
    HW::Every<Clock> stats{statsPeriod, start + statsPeriod};
    Readings         readings{};

    // The filtered temperature; empty until the first conversion has seeded it.
    std::optional<HW::Celsius> tempFiltered{};
    std::chrono::microseconds  drawTime{};
    std::uint32_t              drawn = 0;

    while(true) {
        I2c::turn();
        oled.turn();

        auto const now = Clock::now();
        if(sample.due(now)) {
            // The datasheet's formula, in quantities, from common/Units.hpp; the filter
            // is quantity arithmetic too, so nothing here can mix a count with a degree.
            auto const t = HW::Adc::toCelsius(Adc::readOnce<tempChannel>());
            tempFiltered = tempFiltered ? *tempFiltered + (t - *tempFiltered) * filterGain : t;

            readings.celsius    = *tempFiltered;
            readings.a0Fraction = HW::Adc::fraction(Adc::readOnce<a0Channel>());
            readings.uptime     = std::chrono::duration_cast<std::chrono::seconds>(now - start);

            // A new frame per sample, if the bus has finished the previous one. The draw
            // time is what the gfx mono path costs on this core; the transfer runs in the
            // background on the I2C interrupt.
            auto const t0 = Clock::now();
            if(renderer.frame([&](auto& c) { page(c, readings); })) {
                drawTime
                  += std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
                ++drawn;
            }
        }

        if(stats.due(now)) {
            apply(toggle(HW::Pin::led{}));
            // A duration divided by a count is a duration; the log prints it with its unit,
            // so the number and the "us" cannot drift apart.
            UC_LOG_I(
              "{:.1f} C, A0 {} %, {} frames in {}, draw {} per frame, oled {} "
              "errors {}",
              readings.celsius.numerical_value_in(HW::si::degree_Celsius),
              readings.a0Percent(),
              drawn,
              statsPeriod,
              drawn != 0 ? drawTime / drawn : std::chrono::microseconds{0},
              oled.link(),
              oled.errors());
            drawTime = std::chrono::microseconds{};
            drawn    = 0;
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
