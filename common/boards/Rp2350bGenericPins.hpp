#pragma once
// The pin table of Rp2350bGeneric.hpp: included by Board.hpp, after HWConfigCommon.hpp has brought the drivers in (HW::Gpio, the
// chip's pin traits). The board's chip and constants (Rp2350bGeneric.hpp) reach every TU earlier, through kvasir_config.hpp.
#include "HWConfigCommon.hpp"
#include "Rp2350bGeneric.hpp"

// The two places this table differs from the Feather's (pinmaps/Feather.hpp).
namespace HW::PinMap {
inline constexpr int firstAdcGpio = 40;   // A0..A3 on GPIO 40..43: the B variant's channels 0..3
inline constexpr int neopixelGpio = 37;   // reachable only from the PIO GPIO window at 16
}   // namespace HW::PinMap

#include "pinmaps/Feather.hpp"

// What is specific to this board beyond the shared checks in Board.hpp: the NeoPixel is
// above the default PIO window, which is what 76_ws2812_gpio37 exists to exercise.
static_assert(Kvasir::Io::pinNumber(HW::Pin::neopixel{}) >= 32,
              "this board exists for a NeoPixel above GPIO 31 (76_ws2812_gpio37)");
