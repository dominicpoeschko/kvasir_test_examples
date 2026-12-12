// 51_i2c_ht16k33: a four-digit seven-segment LED display on an HT16K33 backpack shows
// the uptime as MM:SS with a blinking colon; every ten seconds the brightness steps down
// and the blink rate cycles. A write-only chip on the I2C device engine. pico-examples'
// i2c/ht16k33_i2c.
//
// What it shows
//   - Chips::Ht16k33 (kvasir_devices/.../I2C/chips/Ht16k33.hpp): no registers, no reads;
//     Init is four command bytes, and three write groups (Display, Brightness, Blink) are
//     what the application sets. Initial values are written at bring-up and again after
//     every re-probe, so a display that is unplugged and plugged back in comes up right;
//     the application's own state starts from the same Brightness::Initial / Blink::Initial
//   - Ht16k33::fourDigits(): the segment table and the Adafruit backpack's row layout; the
//     MM:SS digit split is a constexpr function checked at compile time
//   - the engine coalesces: setting a value twice between turns writes it once
//   - the bus as HW::I2cBus with 32 bytes of callback storage (common/Buses.hpp): the
//     Display write is one longer transaction than the engine's default holds
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Ht16k33.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <utility>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock, 400'000, 4, 32>;

namespace Chips = Kvasir::I2C::Chips;
using Display   = Kvasir::I2C::Device<I2c, Clock, Chips::Ht16k33>;   // 0x70; At<0x71>.. by A0..A2

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace {
using Ht = Chips::Ht16k33;

// The colon blinks at the tick; every StepPeriod the brightness drops a step (wrapping to
// the chip's initial value) and the blink mode moves on to the next of the chip's
// BlinkRateCount.
constexpr auto                  tickValue      = 500ms;
constexpr auto                  stepPeriod     = 10s;
constexpr Ht::Brightness::Value brightnessStep = 4;
static_assert(stepPeriod % tickValue == 0ms,
              "a step has to land on a tick");
static_assert(brightnessStep <= Ht::Brightness::initial);

/// MM:SS as four digits for the backpack, the minutes wrapping at 100.
constexpr std::array<std::uint8_t,
                     4>
mmss(std::chrono::seconds uptime) {
    auto const minutes = std::chrono::duration_cast<std::chrono::minutes>(uptime).count() % 100;
    auto const seconds = (uptime % 1min).count();
    return {static_cast<std::uint8_t>(minutes / 10),
            static_cast<std::uint8_t>(minutes % 10),
            static_cast<std::uint8_t>(seconds / 10),
            static_cast<std::uint8_t>(seconds % 10)};
}

static_assert(mmss(0s)
              == std::array<std::uint8_t,
                            4>{0,
                               0,
                               0,
                               0});
static_assert(mmss(12min + 34s)
              == std::array<std::uint8_t,
                            4>{1,
                               2,
                               3,
                               4});
static_assert(mmss(100min + 5s)
              == std::array<std::uint8_t,
                            4>{0,
                               0,
                               0,
                               5});

constexpr Ht::BlinkRate nextBlinkRate(Ht::BlinkRate r) {
    return static_cast<Ht::BlinkRate>((std::to_underlying(r) + 1) % Ht::blinkRateCount);
}

static_assert(nextBlinkRate(Ht::BlinkRate::hz0p5) == Ht::BlinkRate::off);

constexpr Ht::Brightness::Value nextBrightness(Ht::Brightness::Value b) {
    return b >= brightnessStep ? static_cast<Ht::Brightness::Value>(b - brightnessStep)
                               : Ht::Brightness::initial;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("51_i2c_ht16k33: {} at {:#04x} on I2C{}, a step every {}",
             Display::Chip::name,
             Display::address,
             HW::Board::i2cInstance,
             stepPeriod);

    Display display{};

    HW::Every<Clock>      tick{tickValue};
    std::uint32_t         ticks      = 0;
    Ht::Brightness::Value brightness = Ht::Brightness::initial;
    Ht::BlinkRate         blink      = Ht::Blink::initial;

    while(true) {
        I2c::turn();
        display.turn();

        if(tick.due()) {
            ++ticks;
            auto const uptime = ticks * tickValue;
            auto const colon  = ticks % 2 == 0;
            display.set<Ht::Display>(
              Ht::fourDigits(mmss(std::chrono::duration_cast<std::chrono::seconds>(uptime)),
                             colon));
            if(uptime % stepPeriod == 0ms) {
                brightness = nextBrightness(brightness);
                blink      = nextBlinkRate(blink);
                display.set<Ht::Brightness>(brightness);
                display.set<Ht::Blink>(blink);
                auto const digits = mmss(std::chrono::duration_cast<std::chrono::seconds>(uptime));
                UC_LOG_I("{}{}:{}{}: brightness {}/{}, blink {} ({} display writes, {})",
                         digits[0],
                         digits[1],
                         digits[2],
                         digits[3],
                         brightness,
                         Ht::Brightness::initial,
                         std::to_underlying(blink),
                         display.writes<Ht::Display>(),
                         display.link());
                apply(toggle(HW::Pin::led{}));
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
