#pragma once
// The Adafruit Feather RP2350 with HSTX (learn.adafruit.com/adafruit-feather-rp2350/pinouts):
// pin names as printed on the silkscreen, mapped to RP2350 GPIO numbers, plus which
// peripheral instance each header bus is. Included by kvasir_config.hpp; the examples never include
// this file directly.
//
// A board header owns the board's constants (HW::Board); the chip (Chip::part, which every
// driver's pin table and block count keys on) comes from the chip package. kvasir_config.hpp
// reads it first, so both reach every TU before any chip header. The pin table comes after
// HWConfigCommon.hpp has brought the drivers in: FeatherRp2350Pins.hpp (pinmaps/Feather.hpp,
// shared with the RP2350B board). Board.hpp then checks the table against the chip package.
//
// A pin is a type: `HW::Pin::led` is Io::PinLocation<0, 7>, and every pin operation
// (makeOutput, set, clear, toggle, read, a driver's pin config) is a compile-time register
// action on that type. Nothing here touches hardware.
#include <chip/rp_common/PinConfig.hpp>

// The 60-pin RP2350A: 30 GPIOs. GPIO 30..47 is a compile error here rather than a mystery on
// the bench (Io.hpp's isValidPinLocation checks ChipTraits<Chip::part>::pinCount).
// Kvasir::Chip::part: from the chip package (chip_rp2350, KVASIR_RP2350_MPU=RP2350A, the default)

#include <cstdint>
#include <string_view>

namespace HW {
// Which instance each header bus is, so an example's driver config says
// `HW::Board::I2cInstance` rather than a number that is only right on one board, and the
// board facts an example needs beyond pins (Board.hpp states the contract).
struct Board {
    static constexpr std::string_view name = "Adafruit Feather RP2350 HSTX";

    static constexpr unsigned i2cInstance    = 1;   // STEMMA QT on GPIO2/3
    static constexpr unsigned uartInstance   = 0;   // TX/RX on GPIO0/1
    static constexpr unsigned spiInstance    = 0;   // SCK/MO/MI on GPIO22/23/20
    static constexpr unsigned ethSpiInstance = 0;   // the W5500 shares that header
    static constexpr bool     wifi           = false;

    static constexpr std::uint32_t flashBytes = 8U * 1024U * 1024U;   // W25Q64, 8 MiB
    static constexpr auto          crystalHz  = 12'000'000;
};
}   // namespace HW
