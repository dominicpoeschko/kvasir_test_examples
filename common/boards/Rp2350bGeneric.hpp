#pragma once
// A bare 80-pin RP2350B (48 GPIOs), not a product board: the pin assignments are the ones a
// board *could* have, chosen so every example's compile-time pin checks pass on the B
// variant. Included by kvasir_config.hpp; the examples never include this file directly.
//
// Why this board exists: the RP2350A the other four RP2350 trees build for has 30 GPIOs, so
// `Kvasir::Io::isValidPinLocation` rejects anything above 29 and no example can name a pin a
// PIO state machine cannot reach with GPIOBASE at 0. That upper half of the pin range is
// exactly where the PIO GPIO-window bug lives, so 76_ws2812_gpio37 (the only RP2350B_ONLY
// example) is built here and nowhere else.
//
// The table is the Feather's (pinmaps/Feather.hpp), so the two headers read the same and an
// example that moves between them changes nothing. Two groups had to move, because the B
// variant puts them elsewhere, and they are the two constants below:
//
//   a0..a3    GPIO 40..43. The A variant's ADC is on 26..29; the B variant's eight channels
//             are GPIO 40..47 (chip/rp_common/ADC.hpp) - Board.hpp's channel check says so.
//   neopixel  GPIO 37, above the 32 pins a PIO state machine sees from GPIOBASE 0 - the
//             point of this board.
#include <chip/rp_common/PinConfig.hpp>

// The 80-pin RP2350B: 48 GPIOs, the only tree where a GPIO above 29 compiles at all.
// Kvasir::Chip::part: from the chip package (chip_rp2350, KVASIR_RP2350_MPU=RP2350B, CMakeLists.txt)

#include <cstdint>
#include <string_view>

namespace HW {
// Which instance each header bus is, so an example's driver config says
// `HW::Board::I2cInstance` rather than a number that is only right on one board.
struct Board {
    static constexpr std::string_view name = "generic RP2350B";

    static constexpr unsigned i2cInstance    = 1;   // SDA/SCL on GPIO2/3
    static constexpr unsigned uartInstance   = 0;   // TX/RX on GPIO0/1
    static constexpr unsigned spiInstance    = 0;   // SCK/MO/MI on GPIO22/23/20
    static constexpr unsigned ethSpiInstance = 0;
    static constexpr bool     wifi           = false;

    static constexpr std::uint32_t flashBytes = 4U * 1024U * 1024U;   // 4 MiB, an assumption
    static constexpr auto          crystalHz  = 12'000'000;
};
}   // namespace HW
