#pragma once
// The chip's ADC channels, for the examples that read the ADC (06, 18, 24, 25, 29, 31):
//
//     Adc::readOnce<HW::Adc::TempChannel>()
//     Adc::readOnce<HW::Adc::channelOf(HW::Pin::a0{})>()
//
// The temperature sensor's AINSEL is 4 on the RP2040 and the RP2350A and 8 on the RP2350B,
// whose GPIO40..47 take channels 0..7, so a literal is right on all but one tree; the chip
// package (chip/rp_common/ADC.hpp) knows which variant the board header named. These two
// names need Board.hpp, which is why they are not in Units.hpp (host-compilable); the
// conversions of a result to volts and degrees are there, in HW::Adc as well.
#include "Board.hpp"

#include <cstdint>

namespace HW::Adc {

/// The temperature sensor's AINSEL channel on this chip variant.
inline constexpr std::uint8_t tempChannel = Kvasir::ADC::tempSensorChannel;

/// The AINSEL channel of an ADC-capable pin; a pin without one on this variant is a build
/// error (chip/rp_common/ADC.hpp).
template<typename Pin>
consteval std::uint8_t channelOf(Pin p) {
    return Kvasir::ADC::channelOf(p);
}

}   // namespace HW::Adc
