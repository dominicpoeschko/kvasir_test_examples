#pragma once
// The Raspberry Pi Pico W (RP2040): the same pin map as the Pico 2 W
// (pinmaps/PicoRadio.hpp, shared with Pico2W.hpp), whose board it is the predecessor of.
// Selected with -DEXAMPLES_BOARD=pico_w. Included by kvasir_config.hpp; the examples never include
// this file directly.
#include <chip/rp_common/PinConfig.hpp>

// The RP2040: 30 GPIOs, two PIO blocks, one TIMER, no TRNG. This tree builds against the
// chip_rp2040 package (CMakeLists.txt computes CHIP_ROOT from the board).
// Kvasir::Chip::part: from the chip package (chip_rp2040, KVASIR_CHIP_RP2040)

#include <cstdint>
#include <string_view>

namespace HW {
struct Board {
    static constexpr std::string_view name = "Raspberry Pi Pico W";

    static constexpr unsigned i2cInstance  = 0;
    static constexpr unsigned uartInstance = 0;
    static constexpr unsigned spiInstance  = 1;
    static constexpr bool     wifi         = true;   // the radio is the link
    // Where a wired Ethernet module goes beside the radio (Pin::eth_*, 220): SPI0. Not the link of the net examples.
    static constexpr unsigned ethSpiInstance = 0;

    static constexpr std::uint32_t flashBytes = 2U * 1024U * 1024U;   // 2 MiB
    static constexpr auto          crystalHz  = 12'000'000;
};
}   // namespace HW
