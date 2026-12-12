// 79_spi_display_pack: the Pimoroni Pico Display Pack - a 1.14" 240 x 135 IPS panel with a
// Sitronix ST7789V on a 4-wire SPI bus, four buttons and an RGB LED - on a Pico-footprint board.
// Colour bars at boot, then a full-screen fill in a new colour as fast as the bus takes it, the
// frame rate once a second; button A..Y picks the bars or one of three fills, the LED shows which.
//
// What it shows
//   - Kvasir::St7789::Panel (kvasir_devices/.../Display/St7789.hpp): the DCS panel driver with the
//     ST7789V's chip policy - the same state machine that runs the CO5300 and ST77916 over QSPI
//   - Kvasir::Display::SpiDcsBus (Display/SpiDcsBus.hpp): a DCS panel on the queued SPI master, D/C
//     switched between the command byte and its parameters inside one chip select, the pixels by DMA
//     straight from memory, a fill as 16-bit frames of one repeated pixel (no buffer)
//   - a bus of the example's own, not the board's: the pack's pins are the pack's (SPI0, GP16..20)
//   - a module with no MISO and its reset on RUN: nothing is read back, SWRESET is the reset
//
// The pins, from the pack's schematic (~/datasheeds/other/Pico_Display_Pack_Schematic.md): DC GP16,
// CS GP17, SCK GP18, MOSI GP19, backlight enable GP20; buttons A/B/X/Y GP12..15 to GND with no
// pull-up on the pack; the RGB LED on GP6/7/8, common anode on 3V3: LOW lights a colour. GP18 is
// SPI0 SCK and GP19 SPI0 TX (RP2350 data sheet, GPIO function table, F1).
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/SPIQueued.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Devices/Display/SpiDcsBus.hpp>
#include <kvasir/Devices/Display/St7789.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <ratio>

using namespace std::chrono_literals;

namespace Pack {
using Dc        = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin16));
using Cs        = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin17));
using Sck       = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin18));
using Mosi      = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin19));
using Backlight = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin20));
using ButtonA   = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin12));
using ButtonB   = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin13));
using ButtonX   = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin14));
using ButtonY   = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin15));
using LedR      = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin6));
using LedG      = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin7));
using LedB      = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::pin8));
}   // namespace Pack

namespace HW {
// Chip select idle high, the backlight on, the LED dark (high), the buttons with the pad's pull-up
// the pack does not have.
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutputInitHigh(Pack::Cs{}),
             makeOutput(Pack::Dc{}),
             makeOutputInitHigh(Pack::Backlight{}),
             makeOutputInitHigh(Pack::LedR{}),
             makeOutputInitHigh(Pack::LedG{}),
             makeOutputInitHigh(Pack::LedB{}),
             action(Kvasir::Io::Action::inputPU, Pack::ButtonA{}),
             action(Kvasir::Io::Action::inputPU, Pack::ButtonB{}),
             action(Kvasir::Io::Action::inputPU, Pack::ButtonX{}),
             action(Kvasir::Io::Action::inputPU, Pack::ButtonY{}));
};

struct DmaConfig {
    static constexpr auto numberOfChannels     = 2;
    static constexpr auto callbackFunctionSize = 8;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

// SPI0 on the pack's pins, write-only. The ceiling here is the ST7789V's write clock (15 MHz, 66 ns
// TSCYCW); the panel's requests ask for that, and the master rounds down to what clk_peri divides to.
struct PackSpiConfig {
    static constexpr auto clockSpeed = clockSpeedValue;   // the PL022 counts clk_peri

    static constexpr auto instance         = 0;
    static constexpr auto sclkPinLocation  = Pack::Sck{};
    static constexpr auto mosiPinLocation  = Pack::Mosi{};
    static constexpr auto misoPinLocation  = Kvasir::Io::NotUsed<>{};
    static constexpr auto baudRate         = 15'000'000;
    static constexpr auto maxBaudRateError = std::ratio<1, 4>{};
    static constexpr auto mode             = Kvasir::Hal::ClockMode::mode0;
    static constexpr auto isrPriority      = 3;
};
}   // namespace HW

using Clock = HW::SystickClock;

using Spi = Kvasir::SPI::SPIQueued<
  HW::PackSpiConfig,
  Clock,
  HW::Dma,
  Kvasir::SPI::
    QueuedDma<HW::Dma, HW::Dma::Channel::ch0, HW::Dma::Channel::ch1, HW::Dma::Priority::low>>;

using Lcd = Kvasir::Display::SpiDcsBus<Spi, Clock, Pack::Cs, Pack::Dc>;

// The 1.14" module in landscape: 240 x 135 out of the controller's 240 x 320, at column 40 and row
// 53 of its memory, and an IPS glass that wants the colours inverted. Offsets and inversion come from
// Pimoroni's own driver (pimoroni-pico, st7789.cpp), not from a data sheet: check them on the glass.
struct PackPanel : Kvasir::Display::DcsDefaults {
    static constexpr int          width        = 240;
    static constexpr int          height       = 135;
    static constexpr int          columnOffset = 40;
    static constexpr int          rowOffset    = 53;
    static constexpr bool         invert       = true;
    static constexpr std::uint8_t madctl
      = Kvasir::Display::Dcs::Madctl::columnOrder | Kvasir::Display::Dcs::Madctl::exchange;
};

// No reset line of its own: the LCD's RESX is on RUN, and the init script's SWRESET does the rest.
using Panel = Kvasir::St7789::Panel<Clock, Lcd, Kvasir::NoReset, PackPanel>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         HW::Dma,
                                         Spi>;

namespace {
using Rgb565 = Kvasir::Display::Rgb565;
using Rect   = Kvasir::Display::Rect;

constexpr Rgb565 rgb(std::uint8_t r,
                     std::uint8_t g,
                     std::uint8_t b) {
    auto const v
      = static_cast<std::uint16_t>(((r & 0xF8U) << 8U) | ((g & 0xFCU) << 3U) | (b >> 3U));
    return Rgb565{std::byte(v >> 8U), std::byte(v & 0xFFU)};
}

constexpr std::array<Rgb565, 8> barColours{rgb(255, 255, 255),
                                           rgb(255, 255, 0),
                                           rgb(0, 255, 255),
                                           rgb(0, 255, 0),
                                           rgb(255, 0, 255),
                                           rgb(255, 0, 0),
                                           rgb(0, 0, 255),
                                           rgb(0, 0, 0)};

enum class Show : std::uint8_t { bars, red, green, blue };

bool pressed(auto pin) { return get<0>(apply(read(pin))) == 0; }

/// One of the LED's colours, active low.
template<typename Pin>
void ledColour(bool on) {
    if(on) {
        apply(clear(Pin{}));
    } else {
        apply(set(Pin{}));
    }
}

/// One colour per mode, white for the bars.
void led(Show s) {
    ledColour<Pack::LedR>(s == Show::bars || s == Show::red);
    ledColour<Pack::LedG>(s == Show::bars || s == Show::green);
    ledColour<Pack::LedB>(s == Show::bars || s == Show::blue);
}

void drawBars() {
    constexpr int barWidth = PackPanel::width / static_cast<int>(barColours.size());
    for(std::size_t i = 0; i < barColours.size(); ++i) {
        int const x = static_cast<int>(i) * barWidth;
        int const w = i + 1 == barColours.size() ? PackPanel::width - x : barWidth;
        while(!Panel::ready()) { Panel::turn(); }
        Panel::fill(Rect{x, 0, w, PackPanel::height}, barColours[i]);
    }
}

/// The next shade of the mode's colour, so every frame differs.
Rgb565 shade(Show          s,
             std::uint32_t n) {
    auto const v = static_cast<std::uint8_t>(64U + (n * 8U) % 192U);
    switch(s) {
    case Show::red:   return rgb(v, 0, 0);
    case Show::green: return rgb(0, v, 0);
    case Show::blue:  return rgb(0, 0, v);
    case Show::bars:  break;
    }
    return rgb(0, 0, 0);
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("79_spi_display_pack: {} {}x{} on SPI0, {} Hz write clock",
             Kvasir::St7789::Chip::name,
             PackPanel::width,
             PackPanel::height,
             Lcd::writeHz);

    Panel::restart();
    Show             show   = Show::bars;
    bool             drawn  = false;
    std::uint32_t    frames = 0;
    std::uint32_t    total  = 0;
    HW::Every<Clock> report{1s, Clock::now() + 1s};
    led(show);

    while(true) {
        Panel::turn();

        Show want = show;
        if(pressed(Pack::ButtonA{})) { want = Show::bars; }
        if(pressed(Pack::ButtonB{})) { want = Show::red; }
        if(pressed(Pack::ButtonX{})) { want = Show::green; }
        if(pressed(Pack::ButtonY{})) { want = Show::blue; }
        if(want != show) {
            show  = want;
            drawn = false;
            led(show);
        }

        if(Panel::ready()) {
            if(show == Show::bars) {
                if(!drawn) {
                    drawBars();
                    drawn = true;
                }
            } else {
                Panel::fillScreen(shade(show, total));
                ++frames;
                ++total;
            }
        }

        if(report.due()) {
            if(Panel::failed()) {
                UC_LOG_W("{}: failed ({} failure(s)), bringing it up again",
                         Kvasir::St7789::Chip::name,
                         Panel::failures());
            } else if(show != Show::bars) {
                UC_LOG_I("{} fills/s ({} bytes a frame)",
                         frames,
                         PackPanel::width * PackPanel::height * 2);
            }
            frames = 0;
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
