#pragma once
// A Raspberry Pi Pico (RP2040) on the c001 breakout with a W5500 Ethernet controller on
// SPI0: the Pico 2 + W5500 board's pin map (pinmaps/PicoBreakout.hpp, shared with
// Pico2W5500.hpp) on the original Pico, whose header is pin-compatible. Selected with
// -DEXAMPLES_BOARD=pico. Included by kvasir_config.hpp; the examples never include this file
// directly.
#include <chip/rp_common/PinConfig.hpp>

// The RP2040: 30 GPIOs, two PIO blocks, one TIMER, no TRNG. This tree builds against the
// chip_rp2040 package (CMakeLists.txt computes CHIP_ROOT from the board).
// Kvasir::Chip::part: from the chip package (chip_rp2040, KVASIR_CHIP_RP2040)

#include <cstdint>
#include <string_view>

namespace HW {
struct Board {
    static constexpr std::string_view name = "Raspberry Pi Pico + W5500 (c001 breakout)";

    static constexpr unsigned i2cInstance    = 0;
    static constexpr unsigned uartInstance   = 0;
    static constexpr unsigned spiInstance    = 1;
    static constexpr unsigned ethSpiInstance = 0;
    static constexpr bool     wifi           = false;

    static constexpr std::uint32_t flashBytes = 2U * 1024U * 1024U;   // 2 MiB
    static constexpr auto          crystalHz  = 12'000'000;
};
}   // namespace HW
