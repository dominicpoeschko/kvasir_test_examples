// 247_i2c_ktd2026: an RGB LED on a KTD2026 that blinks and breathes by itself. The program
// sets one colour with its flash timing every 5 s and does nothing for the LED in between:
// the part's own timer and ramps run it.
//
// What it shows
//   - Chips::Ktd2026 (kvasir_devices/.../I2C/chips/Ktd2026.hpp): a colour is {r, g, b} and,
//     for one that is not steady, {.period, .on, .rise, .fall} as std::chrono durations
//   - `on` is the lit time of a cycle, the rise included; a period of 0 is a steady colour
//   - one write group, seven one-register transactions: ramp times, the three currents, flash
//     period, on-time, then channel control, which says steady or flash timer 1 per channel
//   - the times are rounded to the part's steps: periodCode(), periodOfCode(), onCode() and
//     rampCode() are constexpr, so what a colour becomes can be checked at compile time
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Ktd2026.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock>;

namespace Chips = Kvasir::I2C::Chips;
using Led       = Kvasir::I2C::Device<I2c, Clock, Chips::Ktd2026<>>;   // 0x30

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace {
using Ktd = Chips::Ktd2026<>;

struct Scene {
    std::string_view name;
    Ktd::Rgb         colour;
};

constexpr auto sceneTime = 5s;

// 16 is 2 mA: a current level is 1..192 for 0.125..24 mA.
constexpr auto scenes = std::to_array<Scene>({
  {      "steady blue",                                                                {0, 0, 16}},
  {   "breathing blue", {0, 0, 16, {.period = 1664ms, .on = 832ms, .rise = 768ms, .fall = 768ms}}},
  {        "blink red",                                   {16, 0, 0, {.period = 1s, .on = 500ms}}},
  {"short green flash",                                   {0, 16, 0, {.period = 2s, .on = 128ms}}},
  {             "dark",                                                                        {}},
});

// The breathing times are steps of the part's own: nothing is rounded.
static_assert(Ktd::periodOfCode(Ktd::periodCode(1664ms)) == 1664ms);
static_assert(Ktd::onCode(832ms,
                          1664ms)
              == 128);
static_assert(Ktd::rampCode(768ms) == 6);
// 1 s is not: the part runs 1.024 s, and Reg2 keeps the 500 ms as 125/256 of that.
static_assert(Ktd::periodOfCode(Ktd::periodCode(1s)) == 1024ms);
static_assert(Ktd::onCode(500ms,
                          1s)
              == 125);
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("247_i2c_ktd2026: {} at {:#04x} on I2C{}, a colour every {}",
             Led::Chip::name,
             Led::address,
             HW::Board::i2cInstance,
             sceneTime);

    Led led{};

    HW::Every<Clock> next{sceneTime};
    std::size_t      scene = 0;

    while(true) {
        I2c::turn();
        led.turn();

        if(next.due()) {
            auto const& s     = scenes[scene];
            auto const& flash = s.colour.flash;
            led.set<Ktd::Colour>(s.colour);
            if(flash.period == 0ms) {
                UC_LOG_I("{}: steady ({} colour writes, {})",
                         s.name,
                         led.writes<Ktd::Colour>(),
                         led.link());
            } else {
                UC_LOG_I(
                  "{}: period {} (runs {}), on {} ({}/256), ramp codes {}/{} ({} colour writes, "
                  "{})",
                  s.name,
                  flash.period,
                  Ktd::periodOfCode(Ktd::periodCode(flash.period)),
                  flash.on,
                  Ktd::onCode(flash.on, flash.period),
                  Ktd::rampCode(flash.rise),
                  Ktd::rampCode(flash.fall),
                  led.writes<Ktd::Colour>(),
                  led.link());
            }
            scene = (scene + 1) % scenes.size();
            apply(toggle(HW::Pin::led{}));
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
