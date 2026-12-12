// 17_oled_hello: text and shapes on a 128 x 32 SSD1306-family OLED on the I2C header, drawn
// with defender_display's gfx library. The Kvasir take on pico-examples' ssd1306_i2c.
//
// What it shows
//   - common/Oled.hpp: the OLED as a chip description (Chips::Ssd1315<OledConfig>) on the
//     queued I2C bus, HW::Oled = Kvasir::I2C::Device<I2c, Clock, OledChip>; the engine's
//     presence policy underneath (an absent module is parked after three NAKs and probed
//     every 1..30 s, so the program runs with or without the display)
//   - gfx::MonoFrame<Panel, Traits>: draw a frame into the driver's own page RAM (the SSD1306
//     RAM layout, eight vertical pixels a byte) and hand it to the driver
//   - the drawing API: clear, rect, fillCircle, line, Text::draw with a compile-time checked
//     literal (Sans::Lit<"...">) and a Line composed at run time (Sans::Line, pushInt)
//   - gfx::MonoCrispTraits: coverage thresholded instead of dithered, which is what small
//     text on a one-bit panel wants
//   - HW::Every<Clock> (common/Periodic.hpp) for the frame and the statistics periods, and
//     its two dialects: the statistics catch up after a stall, the frame schedule restarts
//     from now when the display could not take a frame
#include "Board.hpp"
#include "Buses.hpp"
#include "Oled.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock>;
using Oled  = HW::Oled<I2c, Clock>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace {
// The panel keeps a reference to the device rather than naming it, so the device is a local
// in main() like any other object; the frame is drawn straight into its page RAM.
using OledDisplay = HW::OledDisplay<Oled>;
static_assert(gfx::MonoPanel<OledDisplay>);

// A face is a type. Sans14 (DejaVu Sans, 14 px, printable ASCII) is checked into gfx/fonts;
// more faces come from mcufont_generate() in CMake, from any TTF.
using Sans = HW::Sans;

constexpr auto framePeriod = 50ms;   // 20 fps: what 128 x 32 bytes at 400 kHz carries easily
constexpr auto statsPeriod = 2s;

// The frame's geometry, named once: the border is one pixel, the text sits inside it with
// a small inset, the ball is a 3 px radius circle that bounces between the border's inner
// edges along the bottom row.
constexpr int border   = 1;
constexpr int textX    = 4;
constexpr int textY    = 2;
constexpr int radius   = 3;
constexpr int diameter = 2 * radius + 1;
constexpr int travel   = HW::OledConfig::width - 2 * border - diameter;   // the ball's run
constexpr int ballY    = HW::OledConfig::height - border - radius - 1;
static_assert(travel > 0,
              "the ball has to fit inside the border");
static_assert(ballY - radius > textY,
              "the ball's row is below the title");

/// One frame: a border, a title, a ball bouncing along the bottom row, the frame count.
template<typename C>
void draw(C&            c,
          std::uint32_t frame) {
    static_assert(C::width == HW::OledConfig::width && C::height == HW::OledConfig::height);
    auto const on  = gfx::Mono::lit();
    auto const off = gfx::Mono::unlit();
    c.clear(off);
    c.rect(0, 0, C::width, C::height, on);

    // A literal is checked against the face at compile time: a glyph Sans14 lacks, or a
    // width the optional box does not hold, is a build error naming both.
    gfx::Text::draw(c, {textX, textY}, Sans::lit<"Hello, Kvasir">, on, gfx::Anchor::topLeft());

    // The ball: there and back along Travel, one pixel a frame.
    auto const t = static_cast<int>(frame % static_cast<std::uint32_t>(2 * travel));
    auto const x = border + radius + (t < travel ? t : (2 * travel) - t);
    c.fillCircle({x, ballY}, radius, on);

    // A reading composed at run time, from fragments checked against the same face.
    Sans::Line line{};
    line.push(Sans::lit<"#">);
    line.pushInt(static_cast<int>(frame));
    gfx::Text::draw(c, {C::width - textX, textY}, line, on, gfx::Anchor::topRight());
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("17_oled_hello: {} x {} OLED at {:#04x} on I2C{}, a frame every {}, stats every {}",
             OledDisplay::width,
             OledDisplay::height,
             HW::OledConfig::address,
             HW::Board::i2cInstance,
             framePeriod,
             statsPeriod);

    Oled                                              oled{};
    gfx::MonoFrame<OledDisplay, gfx::MonoCrispTraits> renderer{OledDisplay{oled}};

    HW::Every<Clock> frame{framePeriod};
    HW::Every<Clock> stats{statsPeriod, Clock::now() + statsPeriod};

    while(true) {
        I2c::turn();   // the bus: timeouts and recovery
        oled.turn();   // the device: bring-up, the page transfers, the absent-probe

        // frame() draws and sends only when the driver is ready (up, present, not sending);
        // otherwise it returns false and nothing is drawn. Then the schedule restarts from
        // now: catching up would send a burst of frames the moment the display is back.
        if(auto const now = Clock::now(); frame.due(now)) {
            if(renderer.frame([&](auto& c) { draw(c, renderer.frames()); })) {
                apply(toggle(HW::Pin::led{}));
            } else {
                frame.skipTo(now);
            }
        }

        if(stats.due()) {
            UC_LOG_I("oled: {}, frames {} errors {}",
                     oled.link(),
                     renderer.frames(),
                     oled.errors());
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
