#pragma once
// A Raspberry Pi Pico 2 on the c001 breakout with a W5500 Ethernet controller on SPI0 (the
// wiring wiznet_playground runs on). Selected with -DEXAMPLES_BOARD=pico2_w5500. Included by
// kvasir_config.hpp; the examples never include this file directly. The pin table is
// pinmaps/PicoBreakout.hpp (through Pico2W5500Pins.hpp), shared with the RP2040 Pico (Pico.hpp).
#include <chip/rp_common/PinConfig.hpp>

// The 60-pin RP2350A: 30 GPIOs.
// Kvasir::Chip::part: from the chip package (chip_rp2350, KVASIR_RP2350_MPU=RP2350A, the default)

#include <cstdint>
#include <string_view>

namespace HW {
struct Board {
    static constexpr std::string_view name = "Raspberry Pi Pico 2 + W5500 (c001 breakout)";

    static constexpr unsigned i2cInstance    = 0;
    static constexpr unsigned uartInstance   = 0;
    static constexpr unsigned spiInstance    = 1;
    static constexpr unsigned ethSpiInstance = 0;
    static constexpr bool     wifi           = false;

    static constexpr std::uint32_t flashBytes = 4U * 1024U * 1024U;   // 4 MiB
    static constexpr auto          crystalHz  = 12'000'000;
};
}   // namespace HW
