#pragma once

// What every example shares beyond the config header: the drivers, the USB backend, the clock tree and the pin facts.
//
// Included by a board's pin table (common/boards/*Pins.hpp), never by an example: the examples include only
// "Board.hpp". The log backend, the log clock and the board's chip come from kvasir_config.hpp, which uc_log/uc_log.hpp
// reads first; the chip headers after it in any order.

#include <uc_log/uc_log.hpp>
// then the chip (no drivers: each header names the drivers it uses) and the USB backend
#include <chip/chip.hpp>
#if defined(KVASIR_DEVICES)   // kvasir::bus defines it: a NO_DEVICES image has no USB device
    #include <chip/rp_common/usb.hpp>
#endif
#include <type_traits>

namespace HW {
using ComBackend = uc_log::ComBackend<uc_log::Tag::User>;

// The chip's half of the USB device (kvasir/Devices/USB): what an example hands to
// Kvasir::USB::CdcAcm and the like, so that its own code names no chip.
#ifdef KVASIR_DEVICES
template<typename Clock, typename Config>
using UsbBackend = Kvasir::USB::Rp::Backend<Clock, Config>;
#endif

// The clock tree: Provides (the check above), coreClockInit() and peripheryClockInit() with
// the same two numbers, spelled once (chip/rp_common/clock_config.hpp).
using ClockSettings = Kvasir::DefaultClockSettings::Settings<clockSpeedValue, crystalSpeed>;

static_assert(std::is_same_v<ClockSettings::Provides,
                             ClockProvides>,
              "ClockProvides (what hzOf() reads) and ClockSettings::Provides (what Startup "
              "checks) must be the same list");

/// GPIO N as a pin type: `HW::Gpio<7>` is Io::PinLocation<0, 7>, and every pin
/// operation (makeOutput, set, clear, toggle, read, a driver's pin config) is a compile-time
/// register action on that type. The board headers build their pin tables from it; a number
/// the chip variant does not have (30 on an RP2350A) fails in the first action on it.
template<int N>
using Gpio = decltype(makePinLocation(Kvasir::Io::port0, Kvasir::Io::Pin<N>{}));

/// What the chip package can say about a board's pin choice, for the board headers'
/// static_asserts: every function takes a pin type (`Pin::led{}`) and answers from the
/// chip's tables (chip/rp_common/PinConfig.hpp, ADC.hpp), so a fact that used to be a
/// comment - "D13 is GPOUT0", "only a B pin can be a PWM counter input" - is checked
/// against the variant the board header named.
namespace PinFacts {
    /// Which CLK_GPOUT generator the pin carries, -1 for none.
    template<typename Pin>
    consteval int gpoutOf(Pin p) {
        return Kvasir::PinConfig::gpoutOf(Kvasir::Chip::part, Kvasir::Io::pinNumber(p));
    }

    /// The PWM slice the pin belongs to, and whether it is the slice's A or B channel
    /// (only a B pin can be a counter input).
    template<typename Pin>
    consteval Kvasir::PinConfig::PwmChannelInfo pwmOf(Pin) {
        return Kvasir::PinConfig::getPwmChannelInfo<Kvasir::Chip::part,
                                                    Kvasir::Io::pinNumber(Pin{})>();
    }

    /// Whether every pin is in the same group of eight GPIOs, i.e. one GpioIrq serves them.
    template<typename First,
             typename... Rest>
    consteval bool oneIrqGroup(First first,
                               Rest... rest) {
        constexpr int groupSize = 8;
        return (
          ...
          && (Kvasir::Io::pinNumber(rest) / groupSize == Kvasir::Io::pinNumber(first) / groupSize));
    }

    template<unsigned Instance,
             typename Pin>
    consteval bool isI2cSda(Pin p) {
        return Kvasir::PinConfig::isValidPin(Kvasir::Chip::part,
                                             Kvasir::PinConfig::Function::i2cSda,
                                             Instance,
                                             Kvasir::Io::pinNumber(p));
    }

    template<unsigned Instance,
             typename Pin>
    consteval bool isI2cScl(Pin p) {
        return Kvasir::PinConfig::isValidPin(Kvasir::Chip::part,
                                             Kvasir::PinConfig::Function::i2cScl,
                                             Instance,
                                             Kvasir::Io::pinNumber(p));
    }

    template<unsigned Instance,
             typename Pin>
    consteval bool isUartTx(Pin p) {
        return Kvasir::PinConfig::isValidPin(Kvasir::Chip::part,
                                             Kvasir::PinConfig::Function::uartTx,
                                             Instance,
                                             Kvasir::Io::pinNumber(p));
    }

    template<unsigned Instance,
             typename Pin>
    consteval bool isUartRx(Pin p) {
        return Kvasir::PinConfig::isValidPin(Kvasir::Chip::part,
                                             Kvasir::PinConfig::Function::uartRx,
                                             Instance,
                                             Kvasir::Io::pinNumber(p));
    }

    template<unsigned Instance,
             typename Pin>
    consteval bool isSpiSck(Pin p) {
        return Kvasir::PinConfig::isValidPin(Kvasir::Chip::part,
                                             Kvasir::PinConfig::Function::spiSck,
                                             Instance,
                                             Kvasir::Io::pinNumber(p));
    }

    /// MOSI: the controller's TX line.
    template<unsigned Instance,
             typename Pin>
    consteval bool isSpiMosi(Pin p) {
        return Kvasir::PinConfig::isValidPin(Kvasir::Chip::part,
                                             Kvasir::PinConfig::Function::spiTx,
                                             Instance,
                                             Kvasir::Io::pinNumber(p));
    }

    /// MISO: the controller's RX line.
    template<unsigned Instance,
             typename Pin>
    consteval bool isSpiMiso(Pin p) {
        return Kvasir::PinConfig::isValidPin(Kvasir::Chip::part,
                                             Kvasir::PinConfig::Function::spiRx,
                                             Instance,
                                             Kvasir::Io::pinNumber(p));
    }
}   // namespace PinFacts
}   // namespace HW
