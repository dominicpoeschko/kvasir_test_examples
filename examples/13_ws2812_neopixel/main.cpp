// 13_ws2812_neopixel: the on-board NeoPixel walks around the colour wheel. The bit timing
// comes from a PIO state machine, the pixel data from a DMA channel - the CPU only looks up
// a colour every 20 ms, in a wheel computed at build time.
//
// What it shows
//   - Kvasir::Pio::WS2812<Clock, Pin, Dma, channel, priority, Config>: a PIO driver. The
//     program is built by the compiler (chip/rp_common/pio/Ws2812Program.hpp) and loaded into the
//     PIO's instruction memory by the Startup list; the state machine, its instruction slots,
//     the DMA channel and the pin are all claimed, so two drivers on one state machine or one
//     program on top of another are build errors
//   - an explicit DMA channel set (Kvasir::DMA::Channels<ch0>) and interrupt line
//   - send() is asynchronous and holds no copy of the pixels: the buffer stays untouched
//     until ready() is true; turn() has to be polled for the driver to notice completion.
//     One buffer is enough, because ready() gates every write to it
//   - the reset (latch) time between frames, and why it is a config value: not every
//     WS2812-family part accepts the same one
//   - a frame period that restarts from now when the driver was not ready, instead of
//     catching up in a burst (HW::Every::skipTo)
//   - a constexpr colour wheel (ColorWheel.hpp, shared with 76_ws2812_gpio37): 360 pixels
//     in flash, one table lookup a frame
#include "Board.hpp"
#include "ColorWheel.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/pio/ws2812.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// One channel, DMA_IRQ_0. The driver polls for completion (the state machine's TX stall flag)
// rather than taking a completion callback, so no callback storage is needed; the interrupt
// priority is stated all the same (the driver's default is 0, the highest).
struct Dma0Config {
    static constexpr auto channels          = Kvasir::DMA::Channels<Kvasir::DMA::DMAChannel::ch0>{};
    static constexpr auto interruptInstance = 0;
    static constexpr auto callbackFunctionSize = 0;
    static constexpr auto isrPriority          = 3;
};

using Dma0 = Kvasir::DMA::DmaBase<Dma0Config>;

// PIO0, state machine 0, program at instruction offset 0. 800 kHz on the wire is the WS2812
// default; the driver checks each of the four pulse widths at compile time against the
// datasheets' acceptance windows. `ResetTime` (default 60 us) is the line-low time that
// latches a frame.
struct NeoPixelConfig {
    static constexpr auto clockSpeed  = HW::clockSpeedValue;   // the PIO counts clk_sys
    static constexpr auto pioInstance = 0;
    static constexpr auto smInstance  = 0;
};

using NeoPixel = Kvasir::Pio::
  WS2812<Clock, HW::Pin::neopixel, Dma0, Dma0::Channel::ch0, Dma0::Priority::low, NeoPixelConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma0,
                                         NeoPixel>;

namespace {
// The wheel itself (Grb, wheelColor(), the Wheel table and its asserts) is ColorWheel.hpp,
// shared with 76_ws2812_gpio37.
using ws2812::Grb;
using ws2812::wheel;

constexpr auto framePeriod = 20ms;
constexpr auto wheelTime   = framePeriod * ws2812::hues;   // 7.2 s around the wheel; logged
}   // namespace

int main() {
    HW::logBoardBanner();

    // The LED clock and the divider are the driver's: 800 kHz on the wire, 12 state-machine
    // cycles a bit, so the machine runs at 9.6 MHz and the divider is clk_sys / 9.6 MHz.
    UC_LOG_I(
      "13_ws2812_neopixel: PIO{} SM{} on GPIO{}, {} kHz, {} cycles a bit, divider {}, "
      "a frame every {}",
      NeoPixelConfig::pioInstance,
      NeoPixelConfig::smInstance,
      Kvasir::Io::pinNumber(HW::Pin::neopixel{}),
      NeoPixel::Config::ledClockSpeed / 1000,
      NeoPixel::Program::cyclesPerBit,
      NeoPixel::divFactor,
      framePeriod);

    // One pixel buffer is enough: the DMA reads it while a frame goes out, and it is only
    // written once ready() says the frame and its reset window are over - which, at 30 us
    // of data plus 60 us of reset per 20 ms frame, is long before the next one is due. It
    // outlives every transfer because this main() never returns.
    std::array<Grb, 1> pixel{};

    HW::Every<Clock> frame{framePeriod};
    std::size_t      hue    = 0;
    std::uint32_t    frames = 0;

    while(true) {
        // Detects the end of the previous frame and starts the reset-time window.
        NeoPixel::turn();

        auto const now = Clock::now();
        if(frame.due(now)) {
            if(!NeoPixel::ready()) {
                // The previous frame is still on the wire or in its reset window: restart
                // the schedule from now. Catching up (`due()` alone) would let the missed
                // frames burst out back to back once the driver is ready.
                frame.skipTo(now);
            } else {
                pixel[0] = wheel[hue];
                hue      = (hue + 1) % wheel.size();

                // [[nodiscard]]: false would mean the previous frame is still going out,
                // which ready() above already ruled out.
                if(NeoPixel::send(std::span<Grb>{pixel})) { ++frames; }

                if(hue == 0) {
                    apply(toggle(HW::Pin::led{}));
                    UC_LOG_I("around the wheel once, {} frames in {}", frames, wheelTime);
                }
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
