// 20_encoder_menu: a rotary encoder with a push switch drives a menu on the OLED. Turn to
// move the cursor, press to act on the entry, hold to reboot. The classic front panel.
//
// What it shows
//   - kvasir_devices' Kvasir::RotaryEncoder and Kvasir::PushButton: two ISR-side decoders,
//     each pin's edges a GpioPinIrq on the shared io_bank0 vector (Startup generates its ISR)
//   - PushButton's event queue and handler(callback): short release, long press, both timed
//     from the edges in the interrupt and delivered to the loop
//   - a menu as data: an enum of entries, an array of their labels sized by it, a cursor of
//     the enum's type, a struct of state the page draws from
//   - Kvasir::Bootrom::reboot(): the restart through the watchdog, from the "hold" gesture
//   - the OLED and its bus from common/Oled.hpp and common/Buses.hpp
#include "Board.hpp"
#include "Buses.hpp"
#include "Oled.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chip/rp_common/GpioIrq.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Devices/PushButton.hpp>
#include <kvasir/Devices/RotaryEncoder.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Rollover.hpp>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

namespace HW {
// The encoder's A, B and switch are inputs with pull-ups; the pads are configured here, the
// interrupt below claims them.
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutput(Pin::led{}),
             action(Kvasir::Io::Action::inputPU, Pin::enc_a{}),
             action(Kvasir::Io::Action::inputPU, Pin::enc_b{}),
             action(Kvasir::Io::Action::inputPU, Pin::enc_sw{}));
};
}   // namespace HW

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock>;
using Oled  = HW::Oled<I2c, Clock>;

// The encoder: every edge on A or B is one count, signed by the phase relation of the two
// lines, so a detent is four counts. `useAcceleration = true` would scale a fast turn.
struct EncoderConfig {
    static constexpr bool useAcceleration = false;
};

using Encoder
  = Kvasir::RotaryEncoder<Clock, HW::Pin::enc_a, HW::Pin::enc_b, std::int32_t, EncoderConfig>;

// The switch: a short release and a long press (800 ms held), `invert` because the pin
// reads low while pressed. Eight events of queue between the interrupt and the loop.
struct ButtonConfig {
    static constexpr bool useShortRelease = true;
    static constexpr bool useLong         = true;
    static constexpr auto longPressTime   = 800ms;
    static constexpr bool invert          = true;
};

using Button = Kvasir::PushButton<Clock, HW::Pin::enc_sw, 8, ButtonConfig>;

// One edge interrupt per pin and edge, all on io_bank0: Startup generates the shared vector's ISR
// (kvasir/StartUp/SharedIsr.hpp), and each pending edge calls its own decoder once.
using Edge  = Kvasir::Io::Edge;
using EncA  = Kvasir::Io::GpioPinIrq<&Encoder::edgeCallback, Edge::both, HW::Pin::enc_a>;
using EncB  = Kvasir::Io::GpioPinIrq<&Encoder::edgeCallback, Edge::both, HW::Pin::enc_b>;
using Press = Kvasir::Io::GpioPinIrq<&Button::edgeCallback, Edge::both, HW::Pin::enc_sw>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         I2c,
                                         EncA,
                                         EncB,
                                         Press>;

namespace {
// The panel keeps a reference to the device rather than naming it, so the device is a local
// in main() like any other object; the frame is drawn straight into its page RAM.
using OledDisplay = HW::OledDisplay<Oled>;
using Sans        = HW::Sans;

/// The entries, in menu order. `count` is one past the last: the size of the label table
/// and the modulus of the cursor.
enum class Entry : std::uint8_t { ledOnOff, blinkOnOff, blinkFaster, blinkSlower, count };

constexpr auto entryCount = std::to_underlying(Entry::count);

// The labels, indexed by Entry. The switch's short press "activates" the one under the cursor.
constexpr std::array<Sans::Checked, entryCount> labels{Sans::lit<"LED on/off">,
                                                       Sans::lit<"Blink on/off">,
                                                       Sans::lit<"Blink faster">,
                                                       Sans::lit<"Blink slower">};

constexpr Sans::Checked const& label(Entry e) { return labels[std::to_underlying(e)]; }

/// The entry `steps` detents away, wrapping at both ends.
constexpr Entry advance(Entry e,
                        int   steps) {
    auto const n = static_cast<int>(entryCount);
    return static_cast<Entry>(((std::to_underlying(e) + steps) % n + n) % n);
}

static_assert(advance(Entry::blinkSlower,
                      1)
              == Entry::ledOnOff);
static_assert(advance(Entry::ledOnOff,
                      -1)
              == Entry::blinkSlower);

// The blink rate's range, and its period at 1 Hz: the toggle interval is half of that
// divided by the rate, and stays a duration all the way to the clock.
constexpr int  minBlinkHz       = 1;
constexpr int  maxBlinkHz       = 20;
constexpr auto blinkPeriodAt1Hz = std::chrono::milliseconds{1s};

constexpr std::chrono::milliseconds toggleInterval(int blinkHz) {
    return blinkPeriodAt1Hz / (2 * blinkHz);
}

static_assert(toggleInterval(minBlinkHz) == 500ms);
static_assert(toggleInterval(maxBlinkHz) == 25ms);

// The encoder: four edges per detent.
constexpr std::int32_t countsPerDetent = 4;

/// The menu's state: what the entries act on, and where the cursor is.
struct Model {
    bool                            led{false};
    int                             blinkHz{2};
    bool                            blinking{false};
    Entry                           cursor{Entry::ledOnOff};
    Kvasir::Rollover<std::uint32_t> lastCount;   // wraps with the count
    std::uint32_t                   presses{0};
};

void activate(Model& m) {
    ++m.presses;
    switch(m.cursor) {
    case Entry::ledOnOff:
        m.led      = !m.led;
        m.blinking = false;
        break;
    case Entry::blinkOnOff:  m.blinking = !m.blinking; break;
    case Entry::blinkFaster: m.blinkHz = std::clamp(m.blinkHz + 1, minBlinkHz, maxBlinkHz); break;
    case Entry::blinkSlower: m.blinkHz = std::clamp(m.blinkHz - 1, minBlinkHz, maxBlinkHz); break;
    case Entry::count:       break;
    }
    UC_LOG_I("press #{}: activate '{}': led {} blinking {} at {} Hz",
             m.presses,
             label(m.cursor).view(),
             m.led,
             m.blinking,
             m.blinkHz);
}

// Two rows of 14 px text on 16 px pitch: the entry under the cursor, inverted, and the next
// one. The panel has to be tall enough for both.
constexpr int rows = 2;
constexpr int rowH = 16;
static_assert(rows * rowH <= HW::OledConfig::height,
              "the menu's rows do not fit the panel");

template<typename C>
void page(C&           c,
          Model const& m) {
    auto const on  = gfx::Mono::lit();
    auto const off = gfx::Mono::unlit();
    c.clear(off);

    for(int row = 0; row < rows; ++row) {
        auto const y = row * rowH;
        if(row == 0) { c.fillRect(0, y, C::width, rowH, on); }
        gfx::Text::draw(c,
                        {4, y + 1},
                        label(advance(m.cursor, row)),
                        row == 0 ? off : on,
                        gfx::Anchor::topLeft());
    }

    // The blink rate in the corner of the second row.
    Sans::Line hz{};
    hz.pushInt(m.blinkHz);
    hz.push(Sans::lit<"Hz">);
    gfx::Text::draw(c, {C::width - 2, rowH + 1}, hz, on, gfx::Anchor::topRight());
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("20_encoder_menu: encoder on enc_a/enc_b, switch on enc_sw, menu on the OLED");

    Oled                                              oled{};
    gfx::MonoFrame<OledDisplay, gfx::MonoCrispTraits> renderer{OledDisplay{oled}};
    Model                                             model{};

    auto nextBlink = Clock::now();
    bool dirty     = true;

    while(true) {
        I2c::turn();
        oled.turn();

        // The encoder: a detent moves the cursor. The count is the ISR's alone to write
        // (edgeCallback), the loop only reads it, and nothing else is published through
        // it, so a relaxed load is all the ordering there is to ask for.
        auto const count = Encoder::cnt.load(std::memory_order_relaxed);
        // the counts wrap: their difference is taken on the unsigned images (Rollover), where
        // count - lastCount on two int32 would be undefined behaviour across the wrap
        auto const moved = Kvasir::Rollover{static_cast<std::uint32_t>(count)} - model.lastCount;
        if(moved >= countsPerDetent || moved <= -countsPerDetent) {
            auto const detents = moved / countsPerDetent;
            model.lastCount += detents * countsPerDetent;
            model.cursor = advance(model.cursor, detents);
            dirty        = true;
            UC_LOG_D("cursor {} (count {})", std::to_underlying(model.cursor), count);
        }

        // The switch: events queued by the interrupt, delivered here.
        Button::handler([&](Button::Event::Type type) {
            switch(type) {
            // one event type for every button; ButtonConfig leaves these two off: never delivered
            case Button::Event::Type::hit:
            case Button::Event::Type::releaseLong: break;
            case Button::Event::Type::releaseShort:
                activate(model);
                dirty = true;
                break;
            case Button::Event::Type::longPress:
                UC_LOG_W("long press: rebooting");
                Kvasir::Bootrom::reboot();
            }
        });

        // The LED, from the model. The toggle interval follows a rate the menu can change
        // between two toggles, so the next deadline is one *current* interval from now
        // rather than a catch-up on the old rate's schedule (HW::Every keeps one period,
        // which is why this deadline is written out).
        if(model.blinking) {
            if(auto const now = Clock::now(); now >= nextBlink) {
                nextBlink = now + toggleInterval(model.blinkHz);
                apply(toggle(HW::Pin::led{}));
            }
        } else if(model.led) {
            apply(set(HW::Pin::led{}));
        } else {
            apply(clear(HW::Pin::led{}));
        }

        // A frame only when something changed and the display can take one.
        if(dirty && renderer.frame([&](auto& c) { page(c, model); })) { dirty = false; }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
