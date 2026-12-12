// 55_spi_max7219: an eight-digit seven-segment display on a MAX7219 counts the seconds
// since boot and dims and brightens over a minute. A write-only SPI device on the SPI
// device engine. pico-examples' spi/max7219_8x7seg_spi (the matrix variant is the same
// driver with Decode = 0 and setRow()).
//
// What it shows
//   - Kvasir::SPI::Max7219<Spi, Clock, Cs, Modules, Decode> (kvasir_devices/.../SPI/chips/Max7219.hpp):
//     the bring-up as a table of (register, value) frames, a shadow of the digit
//     registers, and writes only for the digits that changed - one frame per register
//     across every cascaded module
//   - setNumber(), setDigit() with the BCD decode codes (Dash, Blank, Point), setIntensity()
//   - a device that cannot answer: answering() means the frames went out, and the bus has no
//     MISO (HW::SpiStack with Kvasir::Io::NotUsed for it)
//   - the uptime as a std::chrono duration split with hh_mm_ss, not a bare count; the digit
//     layout as named indices checked against the driver's DigitCount
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/SPI/chips/Max7219.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <ratio>

using namespace std::chrono_literals;

namespace HW {
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutput(Pin::led{}), makeOutputInitHigh(Pin::spi_cs{}));
};
}   // namespace HW

using Clock = HW::SystickClock;

// The MAX7219 takes up to 10 MHz, mode 0; it only listens, so no MISO. From the RP2040's
// 125 MHz clk_peri the nearest rate below 5 MHz is 4.81 MHz (the driver never rounds up),
// so a 5 % miss is allowed.
using Bus = HW::
  SpiStack<5'000'000, Kvasir::Hal::ClockMode::mode0, Kvasir::Io::NotUsed<>, std::ratio<5, 100>>;
using Dma = Bus::Dma;
using Spi = Bus::Queued;

// One module in the chain, every digit BCD-decoded.
constexpr std::size_t  modules   = 1;
constexpr std::uint8_t decodeAll = 0xFF;

using Display = Kvasir::SPI::Max7219<Spi, Clock, HW::Pin::spi_cs, modules, decodeAll>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         Dma,
                                         Spi>;

namespace {
constexpr auto tickValue = 1s;
constexpr auto logPeriod = 10s;
static_assert(logPeriod % tickValue == 0s);

// The layout, digit 0 being the rightmost: two seconds digits, a blank, a dash, two
// minutes digits (the tens digit carries a point that blinks with the seconds), two blanks.
namespace Digit {
    constexpr std::size_t secondsFirst = 0;   // setNumber() fills SecondsCount digits from here
    constexpr std::size_t secondsCount = 2;
    constexpr std::size_t blankInner   = 2;
    constexpr std::size_t dash         = 3;
    constexpr std::size_t minutesOnes  = 4;
    constexpr std::size_t minutesTens  = 5;
    constexpr std::size_t blankOuter0  = 6;
    constexpr std::size_t blankOuter1  = 7;
    constexpr std::size_t last         = blankOuter1;
}   // namespace Digit

static_assert(Digit::last < Display::digitCount,
              HW::msg("the layout uses digits 0..",
                      Digit::last,
                      " but the MAX7219 has ",
                      Display::digitCount));
static_assert(Digit::secondsFirst + Digit::secondsCount <= Digit::blankInner,
              "the seconds digits end before the blank");

// The brightness breathes over one minute: up for the first half, down for the second, from
// 0 at both ends to the driver's full scale (the register's four bits) at the middle.
constexpr auto         breath       = 1min;
constexpr std::uint8_t maxIntensity = Display::maxIntensity;

constexpr std::uint8_t intensityAt(std::chrono::seconds phase) {
    constexpr auto half = std::chrono::seconds{breath} / 2;
    constexpr auto top  = half - 1s;   // the last second of the rise, the first of the fall
    auto const     s    = phase < half ? phase : breath - 1s - phase;
    return static_cast<std::uint8_t>(s.count() * maxIntensity / top.count());
}

/// The intent: never brighter than the rise before it in the first half, never brighter
/// than the fall before it in the second, and the fall mirrors the rise.
consteval bool breathes() {
    constexpr auto half = std::chrono::seconds{breath} / 2;
    for(auto p = 1s; p < half; p += 1s) {
        if(intensityAt(p) < intensityAt(p - 1s)) { return false; }
        if(intensityAt(p) != intensityAt(breath - 1s - p)) { return false; }
    }
    return true;
}

static_assert(intensityAt(0s) == 0,
              "dark at the start");
static_assert(intensityAt(29s) == maxIntensity,
              "full at the end of the rise");
static_assert(intensityAt(30s) == maxIntensity,
              "full at the start of the fall");
static_assert(intensityAt(59s) == 0,
              "dark at the end");
static_assert(breathes(),
              "rising through the first half, the mirror image in the second");
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("55_spi_max7219: {} x {} on CS GPIO{}, SPI{} at {} Hz, status every {}",
             modules,
             Display::name,
             Kvasir::Io::pinNumber(HW::Pin::spi_cs{}),
             Bus::SpiConfig::instance,
             Bus::SpiConfig::baudRate,
             logPeriod);

    Display display{};

    HW::Every<Clock>     tick{tickValue};
    std::chrono::seconds uptime{0};

    while(true) {
        Spi::turn();
        display.turn();

        if(tick.due()) {
            std::chrono::hh_mm_ss<std::chrono::seconds> const t{uptime};
            auto const minutes = std::chrono::duration_cast<std::chrono::minutes>(uptime).count();
            auto const seconds = static_cast<std::uint32_t>(t.seconds().count());
            display.setNumber(0, seconds, Digit::secondsCount);
            display.setDigit(0, Digit::blankInner, Display::blank);
            display.setDigit(0, Digit::dash, Display::dash);
            display.setDigit(0, Digit::minutesOnes, static_cast<std::uint8_t>(minutes % 10));
            display.setDigit(
              0,
              Digit::minutesTens,
              static_cast<std::uint8_t>((minutes / 10) % 10 | (seconds % 2 ? Display::point : 0)));
            display.setDigit(0, Digit::blankOuter0, Display::blank);
            display.setDigit(0, Digit::blankOuter1, Display::blank);
            display.setIntensity(intensityAt(uptime % breath));
            uptime += tickValue;
            if(uptime % logPeriod == 0s) {
                apply(toggle(HW::Pin::led{}));
                UC_LOG_I("{}: answering {}, {} errors, pending {}",
                         uptime,
                         display.answering(),
                         display.errors(),
                         display.pending());
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
