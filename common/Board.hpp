#pragma once
// The board the examples are built for, chosen in CMake (-DEXAMPLES_BOARD=...), which
// hands the header's path over as EXAMPLES_BOARD_HEADER:
//
//   feather_rp2350  (default)  Adafruit Feather RP2350 with HSTX      boards/FeatherRp2350.hpp
//   pico2_w5500                Pico 2 + W5500 on the c001 breakout     boards/Pico2W5500.hpp
//   pico2_w                    Pico 2 W, the CYW43439 radio as the link boards/Pico2W.hpp
//   rp2350b                    a bare 80-pin RP2350B, 48 GPIOs           boards/Rp2350bGeneric.hpp
//   pico                       Pico (RP2040) + W5500 on the c001 breakout boards/Pico.hpp
//   pico_w                     Pico W (RP2040), the radio as the link    boards/PicoW.hpp
//
// The board header defines HW::Board (Kvasir::Chip::part comes from the chip package).
// kvasir_config.hpp includes it before the log backend and the clocks, and uc_log/uc_log.hpp
// reads kvasir_config.hpp first, so every TU has both before any chip header. Its pin table
// (EXAMPLES_BOARD_PINS_HEADER, boards/*Pins.hpp over boards/pinmaps/*.hpp, one per board
// family) comes after HWConfigCommon.hpp (the drivers), so everything downstream keys on those
// two things and not on a CMake define. The two RP2040 boards build against the
// chip_rp2040 package; the examples that use a block the RP2040 lacks (41, 65, 70, 71) are
// not part of their trees, and 67/68 run on the RTC instead of the always-on timer.
//
// This file states the contract every board header meets: the HW::Board constants
// (BoardDescription below), the pin names an example may use (RequiredPins), the link's pins
// (EthLinkPins / WifiLinkPins), and the facts about the table that the chip package can
// check - which bus a pin belongs to, which ADC channel, which PWM slice - as one set of
// static_asserts here, so a seventh board cannot forget one. A board that lacks something
// fails here, on the line that names it, not inside some driver's config.
#ifndef EXAMPLES_BOARD_HEADER
    #error \
      "EXAMPLES_BOARD_HEADER is not defined: CMakeLists.txt sets it from -DEXAMPLES_BOARD=... (e.g. \"boards/FeatherRp2350.hpp\")"
#endif

#ifndef EXAMPLES_BOARD_PINS_HEADER
    #error \
      "EXAMPLES_BOARD_PINS_HEADER is not defined: CMakeLists.txt sets it beside EXAMPLES_BOARD_HEADER"
#endif

#include EXAMPLES_BOARD_PINS_HEADER

#include "AssertMessage.hpp"

#include <array>
#include <chip/rp_common/ADC.hpp>
#include <chip/rp_common/PIO.hpp>
#include <chip/rp_common/flash.hpp>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <string_view>
#include <type_traits>

namespace HW {
// ---- the Board contract -------------------------------------------------------------------
//
// Which instance each bus is (a driver config says `HW::Board::I2cInstance`), whether the
// link is the radio (Net.hpp picks the driver by it) or a W5500 on `EthSpiInstance`, how big
// the flash is (15, 72 stay off the last sectors by it), and the crystal (the clock tree).
// Both chips have two I2C, two UART and two SPI blocks; the flash is whole sectors, which is
// what lets 15 and 72 address its last one.
inline constexpr unsigned busInstances = 2;

template<typename B>
concept BoardDescription = requires {
    { B::name } -> std::convertible_to<std::string_view>;
    { B::i2cInstance } -> std::convertible_to<unsigned>;
    { B::uartInstance } -> std::convertible_to<unsigned>;
    { B::spiInstance } -> std::convertible_to<unsigned>;
    requires std::same_as<std::remove_cv_t<decltype(B::wifi)>, bool>;
    requires std::same_as<std::remove_cv_t<decltype(B::flashBytes)>, std::uint32_t>;
    { B::crystalHz } -> std::convertible_to<std::uint32_t>;
    requires B::i2cInstance < busInstances;
    requires B::uartInstance < busInstances;
    requires B::spiInstance < busInstances;
    requires B::flashBytes > 0;
    requires B::flashBytes % Kvasir::Flash::sectorSize == 0;
    requires B::crystalHz > 0;
} && (B::wifi || requires {
                               { B::ethSpiInstance } -> std::convertible_to<unsigned>;
                               requires B::ethSpiInstance < busInstances;
                           });

static_assert(BoardDescription<Board>,
              msg("HW::Board (",
                  Board::name,
                  ") must define Name, I2cInstance, UartInstance, SpiInstance (each < ",
                  busInstances,
                  "), Wifi (bool), FlashBytes (std::uint32_t, whole sectors of ",
                  Kvasir::Flash::sectorSize,
                  "), crystalHz, and EthSpiInstance unless Wifi"));

// ---- the pin contract ---------------------------------------------------------------------
//
// Every `HW::Pin::` name an example uses. Naming a type that the board header did not
// define is the error, so this list is what a new board header has to satisfy.
//
// Not in the list: a1..a3 (every board defines a1 and a2, four define a3, no example reads
// any of them - they travel in `Pin::AdcPins`, which is checked below, so a board with
// fewer analog pins is not a contract violation); d24 (the Feather family's header pin,
// used by 76_ws2812_gpio37 as its second PIO pin, which builds on the RP2350B board alone);
// the link's pins, which travel as one type, `Pin::LinkPins`, checked by the concept
// Board::Wifi selects.
namespace Pin {
    using RequiredPins = brigand::list<led,
                                       neopixel,
                                       sda,
                                       scl,
                                       uart_tx,
                                       uart_rx,
                                       spi_sck,
                                       spi_mosi,
                                       spi_miso,
                                       spi_cs,
                                       spi_cs2,
                                       a0,
                                       button,
                                       enc_a,
                                       enc_b,
                                       enc_sw,
                                       onewire,
                                       pwm_out,
                                       pwm_in,
                                       clk_out,
                                       pio_out0,
                                       pio_out1,
                                       pio_out2,
                                       pio_out3,
                                       bridge_en,
                                       bridge_en2>;
}   // namespace Pin

/// A pin type: something the chip package can give a GPIO number for.
template<typename P>
concept PinType = requires { Kvasir::Io::pinNumber(P{}); };

/// The W5500's pins, as `Pin::LinkPins` on a board whose link is the Ethernet controller.
template<typename L>
concept EthLinkPins
  = PinType<typename L::eth_sck> && PinType<typename L::eth_mosi> && PinType<typename L::eth_miso>
 && PinType<typename L::eth_cs> && PinType<typename L::eth_rst>;

/// The CYW43439's pins, as `Pin::LinkPins` on a board whose link is the radio.
template<typename L>
concept WifiLinkPins = PinType<typename L::wl_on> && PinType<typename L::wl_cs>
                    && PinType<typename L::wl_data> && PinType<typename L::wl_clk>;

namespace Detail {
    template<typename... Pins>
    consteval bool allPins(brigand::list<Pins...>) {
        return (... && PinType<Pins>);
    }

    template<typename... Pins>
    consteval std::size_t count(brigand::list<Pins...>) {
        return sizeof...(Pins);
    }

    /// Whether the pins are ADC channels 0, 1, 2, ... in list order.
    template<typename... Pins>
    consteval bool adcChannelsInOrder(brigand::list<Pins...>) {
        std::uint8_t expected = 0;
        return (... && (Kvasir::ADC::channelOf(Pins{}) == expected++));
    }

    /// Whether a PIO state machine can name the pin at all: the window its number needs
    /// (chip/rp_common/PIO.hpp: 0, or 16 for GPIO 32..47) has to contain it.
    consteval bool pioReachable(int pin) {
        std::array const pins{static_cast<unsigned>(pin)};
        return Kvasir::Pio::pinsInWindow(pins, Kvasir::Pio::gpioBaseFor(pins));
    }
}   // namespace Detail

static_assert(Detail::allPins(Pin::RequiredPins{}),
              "every HW::Pin:: name must be a pin type");
static_assert(Detail::count(Pin::AdcPins{}) >= 1 && Detail::allPins(Pin::AdcPins{}),
              "Pin::AdcPins lists the analog pins a0, a1, ... in channel order");
static_assert(std::is_same_v<brigand::front<Pin::AdcPins>,
                             Pin::a0>,
              "Pin::AdcPins starts with a0");

static_assert(!Board::wifi || WifiLinkPins<Pin::LinkPins>,
              "a radio board's Pin::LinkPins must carry wl_on, wl_cs, wl_data and wl_clk");
static_assert(Board::wifi || EthLinkPins<Pin::LinkPins>,
              "a W5500 board's Pin::LinkPins must carry eth_sck, eth_mosi, eth_miso, eth_cs "
              "and eth_rst");

// ---- the facts about the table the chip package can check --------------------------------
//
// Once, for every board (HWConfigCommon.hpp, PinFacts): the bus a pin belongs to, the ADC
// channel, the PWM slice, the GPOUT generator, the IRQ group. A fact that used to be a
// comment in each board header - "D13 is GPOUT0", "only a B pin can be a counter input" -
// is a build error against the variant the board header named.
static_assert(PinFacts::isI2cSda<Board::i2cInstance>(Pin::sda{})
                && PinFacts::isI2cScl<Board::i2cInstance>(Pin::scl{}),
              msg("Pin::sda / Pin::scl (GPIO ",
                  Kvasir::Io::pinNumber(Pin::sda{}),
                  " / ",
                  Kvasir::Io::pinNumber(Pin::scl{}),
                  ") are not SDA / SCL of I2C",
                  Board::i2cInstance));
static_assert(PinFacts::isUartTx<Board::uartInstance>(Pin::uart_tx{})
                && PinFacts::isUartRx<Board::uartInstance>(Pin::uart_rx{}),
              msg("Pin::uart_tx / Pin::uart_rx (GPIO ",
                  Kvasir::Io::pinNumber(Pin::uart_tx{}),
                  " / ",
                  Kvasir::Io::pinNumber(Pin::uart_rx{}),
                  ") are not TX / RX of UART",
                  Board::uartInstance));
static_assert(PinFacts::isSpiSck<Board::spiInstance>(Pin::spi_sck{})
                && PinFacts::isSpiMosi<Board::spiInstance>(Pin::spi_mosi{})
                && PinFacts::isSpiMiso<Board::spiInstance>(Pin::spi_miso{}),
              msg("Pin::spi_sck / spi_mosi / spi_miso (GPIO ",
                  Kvasir::Io::pinNumber(Pin::spi_sck{}),
                  " / ",
                  Kvasir::Io::pinNumber(Pin::spi_mosi{}),
                  " / ",
                  Kvasir::Io::pinNumber(Pin::spi_miso{}),
                  ") are not SCK / TX / RX of SPI",
                  Board::spiInstance));

namespace Detail {
    /// The W5500's bus pins against Board::EthSpiInstance; true on a radio board, whose
    /// LinkPins have no eth_* names (the branch is never instantiated there).
    template<bool Wifi,
             typename Pins,
             typename BoardT>
    consteval bool ethSpiPinsMatch() {
        if constexpr(Wifi) {
            return true;
        } else {
            return PinFacts::isSpiSck<BoardT::ethSpiInstance>(typename Pins::eth_sck{})
                && PinFacts::isSpiMosi<BoardT::ethSpiInstance>(typename Pins::eth_mosi{})
                && PinFacts::isSpiMiso<BoardT::ethSpiInstance>(typename Pins::eth_miso{});
        }
    }
}   // namespace Detail

static_assert(Detail::ethSpiPinsMatch<Board::wifi,
                                      Pin::LinkPins,
                                      Board>(),
              "the W5500's eth_sck / eth_mosi / eth_miso are not SCK / TX / RX of "
              "Board::EthSpiInstance");

static_assert(Detail::adcChannelsInOrder(Pin::AdcPins{}),
              msg("Pin::AdcPins must be ADC channels 0, 1, ... in order; a0 (GPIO ",
                  Kvasir::Io::pinNumber(Pin::a0{}),
                  ") is channel ",
                  Kvasir::ADC::channelOf(Pin::a0{})));
static_assert(PinFacts::oneIrqGroup(Pin::enc_a{},
                                    Pin::enc_b{},
                                    Pin::enc_sw{}),
              msg("the encoder's three pins (GPIO ",
                  Kvasir::Io::pinNumber(Pin::enc_a{}),
                  ", ",
                  Kvasir::Io::pinNumber(Pin::enc_b{}),
                  ", ",
                  Kvasir::Io::pinNumber(Pin::enc_sw{}),
                  ") must be in one group of eight (one GpioIrq)"));
static_assert(!PinFacts::pwmOf(Pin::pwm_in{}).isChannelA,
              msg("Pin::pwm_in (GPIO ",
                  Kvasir::Io::pinNumber(Pin::pwm_in{}),
                  ") is a PWM A pin; only a B pin can be a counter input"));
static_assert(PinFacts::pwmOf(Pin::pwm_in{}).channel != PinFacts::pwmOf(Pin::pwm_out{}).channel,
              msg("Pin::pwm_out and Pin::pwm_in are both on PWM slice ",
                  PinFacts::pwmOf(Pin::pwm_in{}).channel,
                  "; the output and the counter input must be on different slices"));
static_assert(PinFacts::gpoutOf(Pin::clk_out{}) >= 0,
              msg("Pin::clk_out (GPIO ",
                  Kvasir::Io::pinNumber(Pin::clk_out{}),
                  ") carries no CLK_GPOUT generator"));
static_assert(Detail::pioReachable(Kvasir::Io::pinNumber(Pin::neopixel{})),
              msg("Pin::neopixel (GPIO ",
                  Kvasir::Io::pinNumber(Pin::neopixel{}),
                  ") is reachable from no PIO GPIO window (0 or 16)"));

// ---- what every example's Startup list carries --------------------------------------------

// The GPIO blocks sit behind the chip's reset controller. Every example's PinConfig derives
// from this and adds its own `initStepPinConfig` with the pins it drives or reads; pins a
// driver owns (a UART's TX, a PWM output, an ADC input) are configured by that driver and must
// *not* be listed here as well: Startup refuses a pin with two owners.
struct PinConfigBase {
    static constexpr auto powerClockEnable
      = list(clear(Kvasir::Peripheral::RESETS::Registers<>::RESET::io_bank0),
             clear(Kvasir::Peripheral::RESETS::Registers<>::RESET::pads_bank0));
};

/// The one pin configuration most examples have: the LED as a push-pull output, driven low.
/// An example whose only pin is the LED lists `HW::LedPinConfig` in its Startup list instead
/// of writing its own PinConfig; one with more pins derives from PinConfigBase and lists the
/// LED among its own. Whoever drives Pin::led - an example's loop, Net.hpp's LinkLed on a
/// W5500 board - needs one of the two in the Startup list; NetPinConfig does not cover it.
struct LedPinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeOutput(Pin::led{}));
};

// ---- the board in the log -----------------------------------------------------------------

/// The chip variant's name, for the banner.
consteval std::string_view chipName(Kvasir::Chip::Part chip) {
    using Kvasir::Chip::Part;
    switch(chip) {
    case Part::rp2040:  return "RP2040";
    case Part::rp2350a: return "RP2350A";
    case Part::rp2350b: return "RP2350B";
    }
    return "?";
}

/// One line every example logs first thing in main(): which board this image was built for,
/// its chip and the core clock, so a log from the wrong tree says so in its first line.
inline void logBoardBanner() {
    UC_LOG_I("board: {} ({}, {} MHz, {} MiB flash)",
             Board::name,
             chipName(Kvasir::Chip::part),
             clockSpeedValue / 1'000'000,
             Board::flashBytes / (1024U * 1024U));
}
}   // namespace HW

// The Startup-list entries every example carries:
//   StackProtector  fills the unused stack with a pattern at boot; turn() from the main loop
//                   checks it and reports how much is left.
//   FaultHandler    HardFault/MemManage/BusFault/UsageFault handler that logs the fault (PC,
//                   registers, the stacked frame) before asserting.
//   Kvasir::Boot::Report<>  right after HW::ComBackend (after a BootGuard): the boot line - version, reset
//                   cause, what the run before ended in - before main. Kvasir::Boot::ReportInMain instead
//                   where main reads the panic/fault records itself and reports by hand.
using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;
