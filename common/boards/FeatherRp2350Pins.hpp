#pragma once
// The pin table of FeatherRp2350.hpp: included by Board.hpp, after HWConfigCommon.hpp has brought the drivers in (HW::Gpio, the
// chip's pin traits). The board's chip and constants (FeatherRp2350.hpp) reach every TU earlier, through kvasir_config.hpp.
#include "FeatherRp2350.hpp"
#include "HWConfigCommon.hpp"

// The two places the Feather's table differs from the RP2350B board's (pinmaps/Feather.hpp).
namespace HW::PinMap {
inline constexpr int firstAdcGpio = 26;   // A0..A3 on GPIO 26..29
inline constexpr int neopixelGpio = 21;
}   // namespace HW::PinMap

#include "pinmaps/Feather.hpp"

// What is specific to this board beyond the shared checks in Board.hpp.
static_assert(HW::Board::ethSpiInstance == HW::Board::spiInstance,
              "the W5500 sits on the SPI header, so both are the same block");
