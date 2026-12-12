// 88_rate_check: a clock divider chosen by the compiler, and the error of what it achieves checked
// by the compiler - for the UART's baud rate and the SPI clock. The example computes both the way
// the chip drivers do (Kvasir::Prescaler), logs wanted / achieved / ppm, and then reads back the
// divider registers the drivers really programmed and compares them with its own result.
//
// What it shows (Kvasir_SDK kvasir/Util/Prescaler.hpp)
//   - exact rates: an achieved rate is a Rational (num / den Hz), never a rounded float; the error
//     in ppm is integer arithmetic, all of it in a constant expression
//   - Prescaler::fromFixedPoint: the PL011's divisor, clk_peri / (16 x baud) as a 16-bit integer
//     and a 6-bit fraction (RP2350 data sheet 12.1.7.1, RP2040 4.2.7.1); the nearest one, and a
//     fraction that rounds to 64/64 carries into the integer
//   - Prescaler::search with Pick::notAbove: the PL022's SCK = clk_peri / (CPSDVSR x (1 + SCR)),
//     CPSDVSR even (RP2350 data sheet 12.3.3.3 / SSPCR0.SCR); an SPI clock is never rounded up, so
//     a slave rated for the wanted rate is never overclocked
//   - Prescaler::assertInTolerance<achieved, wanted, tolerance, "what">(): the drivers' check
//     (UART.hpp `BaudInTolerance`, SPI.hpp), whose message carries the numbers. EXAMPLE88_TOO_TIGHT
//     and EXAMPLE88_DRIVER_TOO_TIGHT make it fail on purpose (README has both messages; the text is built by
//     Kvasir::Diagnostic's Text in a generator through KVASIR_STATIC_ASSERT, only when the check fails)
//
// Judged by the device itself: `RATE|DONE|ok=2|fail=0`.
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/UART.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Prescaler.hpp>
#include <ranges>
#include <ratio>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
namespace P = Kvasir::Prescaler;

// clk_peri runs at the system clock (HWConfigCommon.hpp): what both blocks divide.
constexpr std::uint64_t clkPeri = HW::clockSpeedValue;

// ---- the PL011 --------------------------------------------------------------------------------

// The divisor clk_peri / (16 x baud): integer 1..65535, fraction in 1/64 (UARTIBRD / UARTFBRD).
constexpr P::Fixed pl011{.intMin = 1, .intMax = 65535, .fracBits = 6, .scale = 16};

constexpr auto uartDivider(std::uint64_t baud) { return P::fromFixedPoint(clkPeri, baud, pl011); }

constexpr std::uint32_t uartBaud = 921'600;
constexpr auto          uart     = uartDivider(uartBaud);

// The ppm the log prints, proven here: both clocks, a figure each, within the driver's default.
static_assert(uart.found);
static_assert(uart.errorPpm(uartBaud) > -5000 && uart.errorPpm(uartBaud) < 5000);
static_assert([] {
    P::assertInTolerance<uart.achieved, uartBaud, P::Tolerance{std::ratio<5, 1000>{}}, "UART0">();
    return true;
}());

// The data sheet's own worked example (RP2350 12.1.7.1): 115200 baud from 125 MHz is 67 + 52/64,
// 115207 baud, 0.006 %.
static_assert(P::fromFixedPoint(125'000'000,
                                115'200,
                                pl011)
                .setting
              == P::IntFrac{67,
                            52});
static_assert(P::fromFixedPoint(125'000'000,
                                115'200,
                                pl011)
                .errorPpm(115'200)
              == 64);

#ifdef EXAMPLE88_TOO_TIGHT
static_assert([] {
    P::assertInTolerance<Uart.achieved, uartBaud, P::Tolerance::ppm(10), "UART0 921600 baud">();
    return true;
}());
#endif

// A table of rates and what they come to, all compile time: logged at boot.
struct RateRow {
    std::uint32_t wanted;
    P::IntFrac    divider;
    std::uint64_t achievedMilliHz;
    std::int64_t  ppm;
};

constexpr std::uint64_t milliHz(P::Rational r) { return (r.num * 1000 + r.den / 2) / r.den; }

constexpr auto uartTable = [] {
    std::array<RateRow, 5>             rows{};
    std::array<std::uint32_t, 5> const rates{9'600, 115'200, 921'600, 3'000'000, 7'000'000};
    for(std::size_t i = 0; i < rows.size(); ++i) {
        auto const r = uartDivider(rates[i]);
        rows[i]      = {rates[i], r.setting, milliHz(r.achieved), r.errorPpm(rates[i])};
    }
    return rows;
}();

// ---- the PL022 --------------------------------------------------------------------------------

// SCK = clk_peri / (CPSDVSR x (1 + SCR)), CPSDVSR 2..254 even, SCR 0..255: the total divisor is
// always even. For a rate above clk_peri / 512 a CPSDVSR of 2 reaches every even divisor 2..512,
// so the candidates here are just those - 256 of them, not 32 512 (the driver searches the full
// grid its own way). notAbove: never faster than wanted.
constexpr auto spiDivisor(std::uint64_t want) {
    return P::search(
      clkPeri,
      want,
      std::views::iota(1U, 257U),   // (1 + SCR), with CPSDVSR = 2
      [](unsigned m) { return P::Rational{1, std::uint64_t{m} * 2U}; },
      P::Pick::notAbove);
}

constexpr std::uint32_t spiBaud = 1'000'000;
constexpr auto          spi     = spiDivisor(spiBaud);
static_assert(spi.found
                && !P::above(spi.achieved,
                             spiBaud),
              "an SPI clock is never rounded up");
static_assert(clkPeri / 512 < spiBaud,
              "within reach of CPSDVSR = 2");

constexpr auto spiTable = [] {
    std::array<RateRow, 4>             rows{};
    std::array<std::uint32_t, 4> const rates{400'000, 1'000'000, 7'000'000, 24'000'000};
    for(std::size_t i = 0; i < rows.size(); ++i) {
        auto const r = spiDivisor(rates[i]);
        rows[i]      = {
          rates[i],
          P::IntFrac{2U * r.setting, 0},
          milliHz(r.achieved),
          r.errorPpm(rates[i])
        };
    }
    return rows;
}();

// Would 7 MHz pass the drivers' default 1 %? From 150 MHz it is 150 / 22 = 6.82 MHz, -2.6 %: an
// SPI driver asked for 7 MHz refuses to build on the RP2350 boards. From the RP2040's 125 MHz it
// is 125 / 18 = 6.94 MHz, -0.8 %, and passes.
constexpr bool sevenMHzWithinOnePercent
  = P::inTolerance(spiDivisor(7'000'000).achieved, 7'000'000, P::Tolerance{std::ratio<1, 100>{}});
}   // namespace

// ---- the drivers, configured with the same rates ------------------------------------------------

// The SPI stack with a third DMA channel for the UART's transmitter.
using SpiStack
  = HW::SpiStack<spiBaud, Kvasir::Hal::ClockMode::mode0, HW::Pin::spi_miso, std::ratio<1, 100>, 3>;
using Dma    = SpiStack::Dma;
using SpiBus = SpiStack::Queued;

namespace HW {
// TX only: nothing has to be wired to see the divider in the registers.
struct UartConfig {
    static constexpr auto clockSpeed    = clockSpeedValue;
    static constexpr auto instance      = Board::uartInstance;
    static constexpr auto txPinLocation = Pin::uart_tx{};
    static constexpr auto rxPinLocation = Kvasir::Io::NotUsed<>{};
    static constexpr auto baudRate      = uartBaud;
#ifdef EXAMPLE88_DRIVER_TOO_TIGHT
    static constexpr auto maxBaudRateError = std::ratio<1, 100'000>{};
#else
    static constexpr auto maxBaudRateError = std::ratio<5, 1000>{};
#endif
    static constexpr auto dataBits    = Kvasir::Hal::Uart::DataBits::bits8;
    static constexpr auto parity      = Kvasir::Hal::Uart::Parity::none;
    static constexpr auto stopBits    = Kvasir::Hal::Uart::StopBits::stop1;
    static constexpr auto isrPriority = 3;
};
}   // namespace HW

using UartBus = Kvasir::UART::
  UartBehavior<HW::UartConfig, Clock, Dma, Dma::Channel::ch2, Dma::Priority::low, 16>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         SpiBus,
                                         UartBus>;

namespace {
using UartRegs = Kvasir::Peripheral::UART::Registers<HW::Board::uartInstance>;
using SpiRegs  = Kvasir::Peripheral::SPI::Registers<HW::Board::spiInstance>;

template<typename Field>
std::uint32_t valueOf(Field f) {
    return static_cast<std::uint32_t>(apply(read(f)));
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("88_rate_check: clk_peri {} Hz; UART{} at {} baud, SPI{} at {} Hz",
             clkPeri,
             HW::Board::uartInstance,
             uartBaud,
             HW::Board::spiInstance,
             spiBaud);

    for(auto const& r : uartTable) {
        UC_LOG_I("RATE|UART|wanted {} Hz|divisor {} + {}/64|achieved {}.{:03} Hz|{} ppm",
                 r.wanted,
                 r.divider.integer,
                 r.divider.fraction,
                 r.achievedMilliHz / 1000,
                 r.achievedMilliHz % 1000,
                 r.ppm);
    }
    for(auto const& r : spiTable) {
        UC_LOG_I("RATE|SPI|wanted {} Hz|divisor {}|achieved {}.{:03} Hz|{} ppm",
                 r.wanted,
                 r.divider.integer,
                 r.achievedMilliHz / 1000,
                 r.achievedMilliHz % 1000,
                 r.ppm);
    }
    UC_LOG_I("RATE|SPI|7 MHz within 1 %: {}", sevenMHzWithinOnePercent);

    std::uint32_t ok   = 0;
    std::uint32_t fail = 0;

    // What the UART driver programmed, against the example's own compile-time choice.
    auto const ibrd   = valueOf(UartRegs::UARTIBRD::baud_divint);
    auto const fbrd   = valueOf(UartRegs::UARTFBRD::baud_divfrac);
    bool const uartOk = ibrd == uart.setting.integer && fbrd == uart.setting.fraction;
    (uartOk ? ok : fail) += 1;
    UC_LOG_I("RATE|CHECK|UART|UARTIBRD {} UARTFBRD {}|expected {} + {}/64|{}",
             ibrd,
             fbrd,
             uart.setting.integer,
             uart.setting.fraction,
             std::string_view{uartOk ? "ok" : "FAIL"});

    // The SPI driver may split the divisor differently (CPSDVSR 4 and SCR 49 for 2 x 100): the
    // product is what sets SCK.
    auto const cpsdvsr = valueOf(SpiRegs::SSPCPSR::cpsdvsr);
    auto const scr     = valueOf(SpiRegs::SSPCR0::scr);
    bool const spiOk   = cpsdvsr * (1U + scr) == 2U * spi.setting;
    (spiOk ? ok : fail) += 1;
    UC_LOG_I("RATE|CHECK|SPI|CPSDVSR {} SCR {} = divisor {}|expected {}|{}",
             cpsdvsr,
             scr,
             cpsdvsr * (1U + scr),
             2U * spi.setting,
             std::string_view{spiOk ? "ok" : "FAIL"});

    UC_LOG_I("RATE|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
