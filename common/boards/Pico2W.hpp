#pragma once
// The Raspberry Pi Pico 2 W: the Pico 2 pinout with the CYW43439 radio as the net examples'
// link (pinmaps/PicoRadio.hpp, shared with the RP2040 Pico W in PicoW.hpp). Selected with
// -DEXAMPLES_BOARD=pico2_w. Included by kvasir_config.hpp; the examples never include this file
// directly.
#include <chip/rp_common/PinConfig.hpp>

// The 60-pin RP2350A: 30 GPIOs.
// Kvasir::Chip::part: from the chip package (chip_rp2350, KVASIR_RP2350_MPU=RP2350A, the default)

#include <cstdint>
#include <string_view>

namespace HW {
struct Board {
    static constexpr std::string_view name = "Raspberry Pi Pico 2 W";

    static constexpr unsigned i2cInstance  = 0;
    static constexpr unsigned uartInstance = 0;
    static constexpr unsigned spiInstance  = 1;
    static constexpr bool     wifi         = true;   // the radio is the link
    // Where a wired Ethernet module goes beside the radio (Pin::eth_*, 220): SPI0. Not the link of the net examples.
    static constexpr unsigned ethSpiInstance = 0;

    static constexpr std::uint32_t flashBytes = 4U * 1024U * 1024U;   // 4 MiB
    static constexpr auto          crystalHz  = 12'000'000;
};
}   // namespace HW
