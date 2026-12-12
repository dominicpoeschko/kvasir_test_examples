// 76_ws2812_gpio37: the same colour wheel as 13, but the NeoPixel sits on GPIO 37 - above the
// 32 pins a PIO state machine can name at once. RP2350B only (the A variant has 30 GPIOs).
//
// The point of the example is the PIO instance's GPIO window. PINCTRL's four bases and
// EXECCTRL's jmp_pin are five bits each, so a state machine reaches 32 GPIOs; the instance's
// GPIOBASE register says *which* 32, by relocating the machines' GPIO 0 in the system
// numbering. Only 0 and 16 are supported. GPIO 37 is therefore reachable only from window 16,
// where the machine calls it pin 21.
//
// The window belongs to the whole instance, not to one machine, so both peripherals below run
// on PIO0 and both have to want the same window. The state machine's pins are on GPIO 24,
// which fits either, so its config names GpioBase explicitly to agree with the LED's derived
// 16; disagreeing is a Startup double-provide error rather than one of the two driving a pad
// 32 away from the one it meant.
//
// What it shows
//   - a pin above 31 driven by a PIO: the driver derives GpioBase from the pin, programs
//     GPIOBASE before it writes any mapping, and writes pin - GpioBase into PINCTRL
//   - two drivers on one PIO instance agreeing on that window, checked at compile time
//   - Kvasir::Pio::StateMachine's own remapping: `setPins` on GPIO 24 becomes set_base 8
//   - the rest of 13_ws2812_neopixel: DMA-fed pixels, asynchronous send(), the reset time,
//     the constexpr colour wheel (13's ColorWheel.hpp, included by relative path) and
//     22's half period for its blink program (its HalfPeriod.hpp, the same way)
#include "../13_ws2812_neopixel/ColorWheel.hpp"
#include "../22_pio_blink/BlinkProgram.hpp"
#include "../22_pio_blink/HalfPeriod.hpp"
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/ws2812.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>

using namespace std::chrono_literals;

// The NeoPixel belongs to the WS2812 driver and GPIO 24 to the state machine, so neither is
// in a PinConfig; the plain LED is LedPinConfig's.
using Clock = HW::SystickClock;

struct Dma0Config {
    static constexpr auto channels          = Kvasir::DMA::Channels<Kvasir::DMA::DMAChannel::ch0>{};
    static constexpr auto interruptInstance = 0;
    static constexpr auto callbackFunctionSize = 0;
    static constexpr auto isrPriority          = 3;
};

using Dma0 = Kvasir::DMA::DmaBase<Dma0Config>;

// PIO0 SM0, program at offset 0. No GpioBase here: the driver derives 16 from GPIO 37, which
// is the whole point - a pin above 31 configures the window it needs, and a config that named
// 0 would be a static_assert instead of a silent write to GPIO 5 (37 with its top bit lost).
struct NeoPixelConfig {
    static constexpr auto clockSpeed  = HW::clockSpeedValue;   // the PIO counts clk_sys
    static constexpr auto pioInstance = 0;
    static constexpr auto smInstance  = 0;
};

using NeoPixel = Kvasir::Pio::
  WS2812<Clock, HW::Pin::neopixel, Dma0, Dma0::Channel::ch0, Dma0::Priority::low, NeoPixelConfig>;

// PIO0 SM1, sharing the instance and therefore the window. The blink program (22_pio_blink/BlinkProgram.hpp)
// toggles GPIO 24 at a rate the loop pushes into the FIFO. GPIO 24 is inside both windows, so
// the driver would derive 0 on its own; GpioBase = 16 is what makes it agree with the LED
// above. The program is loaded past the WS2812's four instructions.
namespace HW {
struct BlinkSmConfig {
    static constexpr auto     clockSpeed    = HW::clockSpeedValue;
    static constexpr auto     pioInstance   = 0;
    static constexpr auto     smInstance    = 1;
    static constexpr auto     programOffset = NeoPixel::Program::instructions.size();
    static constexpr unsigned gpioBase      = 16;
    static constexpr auto     setPins       = brigand::list<Pin::d24>{};
    static constexpr auto     clockDiv      = 1.0;
};
}   // namespace HW

using BlinkSm = Kvasir::Pio::StateMachine<BlinkProgram, HW::BlinkSmConfig>;

// The regression itself, as compile-time facts, so the example fails the build rather than the
// bench if the mapping ever goes back to writing the raw GPIO number into a five-bit field.
// (That GPIO 37 is reachable from *some* window at all is Board.hpp's check on Pin::neopixel.)
static_assert(NeoPixel::pinNumber == 37);
static_assert(NeoPixel::Config::gpioBase == 16,
              HW::msg("GPIO 37 is reachable only from window 16, not ",
                      NeoPixel::Config::gpioBase));
static_assert(NeoPixel::pinIndex == 21,
              HW::msg("37 - 16 is 21, not ",
                      NeoPixel::pinIndex,
                      "; writing 37 into PINCTRL would leave 5"));
static_assert(BlinkSm::gpioBase == NeoPixel::Config::gpioBase,
              "both machines are on PIO0, which has one window for all four");

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma0,
                                         NeoPixel,
                                         BlinkSm>;

namespace {
using ws2812::Grb;
using ws2812::wheel;

constexpr auto framePeriod = 20ms;
constexpr auto wheelTime   = framePeriod * ws2812::hues;   // 7.2 s around the wheel; logged

// SM1's rate: the half period in state-machine cycles from 22's HalfPeriod.hpp, whose
// LoopOverhead has to fit, which at 2 Hz it does by a wide margin.
constexpr std::uint32_t blinkHz = 2;
static_assert(pioblink::rateFits(blinkHz),
              HW::msg("a half period at ",
                      blinkHz,
                      " Hz is shorter than the blink program's loop overhead"));
constexpr auto blinkHalfPeriod = pioblink::halfPeriodCycles(blinkHz);
}   // namespace

int main() {
    HW::logBoardBanner();
    // The two numbers this example exists for: the window the drivers settled on, and the pin
    // index the state machine actually sees for GPIO 37.
    UC_LOG_I("76_ws2812_gpio37: NeoPixel on GPIO{}, PIO0 SM0, GPIOBASE {}, PINCTRL base {}",
             NeoPixel::pinNumber,
             NeoPixel::Config::gpioBase,
             NeoPixel::pinIndex);
    UC_LOG_I("PIO0 SM1 runs the blink program at offset {} on GPIO{} at {} Hz, same window",
             BlinkSm::offset,
             Kvasir::Io::pinNumber(HW::Pin::d24{}),
             blinkHz);

    // Two pixel buffers: the DMA reads one while the next colour is written into the other.
    // They outlive every transfer because this main() never returns.
    std::array<Grb, 2> pixels{};

    HW::Every<Clock> frame{framePeriod};
    std::size_t      hue    = 0;
    std::size_t      which  = 0;
    std::uint32_t    frames = 0;   // this turn of the wheel's

    // One half period into SM1's FIFO; `pull noblock` refills the OSR from X afterwards, so
    // the rate stays put without the loop feeding it.
    if(!BlinkSm::tryPush(blinkHalfPeriod)) { UC_LOG_W("TX FIFO full"); }

    while(true) {
        // Detects the end of the previous frame and starts the reset-time window.
        NeoPixel::turn();

        // ready() first: a frame still going out keeps the deadline, it does not consume it.
        if(NeoPixel::ready() && frame.due()) {
            which         = (which + 1) % pixels.size();
            pixels[which] = wheel[hue];
            hue           = (hue + 1) % wheel.size();

            // [[nodiscard]]: false would mean the previous frame is still going out, which
            // ready() above already ruled out.
            if(NeoPixel::send(std::span{pixels}.subspan(which, 1))) { ++frames; }

            if(hue == 0) {
                apply(toggle(HW::Pin::led{}));
                UC_LOG_I("around the wheel once, {} frames in {}", frames, wheelTime);
                frames = 0;
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
