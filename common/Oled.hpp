#pragma once
// The 128 x 32 SSD1315 OLED on the I2C header, as the GFX examples (17, 18, 20, 30) share
// it: the panel description, the device on the bus, the panel reference gfx draws through,
// and the one typeface. This header pulls the gfx library in, so only an example built with
// add_example(... GFX) includes it.
//
//     using I2c  = HW::I2cBus<Clock>;
//     using Oled = HW::Oled<I2c, Clock>;              // Kvasir::I2C::Device<I2c, Clock, ...>
//     ...
//     Oled oled{};
//     gfx::MonoFrame<HW::OledDisplay<Oled>, gfx::MonoCrispTraits> renderer{HW::OledDisplay<Oled>{oled}};
//     gfx::Text::draw(c, {4, 2}, HW::Sans::Lit<"Hello">, on, gfx::Anchor::TopLeft());
//
// The geometry stays visible as HW::OledConfig::Width / Height / Address, which is what an
// example's layout constants and asserts are written against.
#include "Board.hpp"
#include "gfx/Display.hpp"
#include "gfx/Text.hpp"
#include "gfx/fonts/Sans14.hpp"

#include <cstdint>
#include <kvasir/Devices/I2C/Adapters/MonoPanel.hpp>
#include <kvasir/Devices/I2C/chips/Ssd1306.hpp>

namespace HW {

/// The 0.91" 128 x 32 module at 0x3C. PanelDefaults for everything else: no column offset,
/// no flip, contrast 0x7F, the charge pump on. A 128 x 64 module is Height = 64; a 1.3"
/// SH1106 module wants ColumnOffset = 2 and the Sh1106 chip policy.
struct OledConfig : Kvasir::I2C::Chips::Ssd1306Detail::PanelDefaults {
    static constexpr int          width   = 128;
    static constexpr int          height  = 32;
    static constexpr std::uint8_t address = 0x3C;
};

/// The chip description: an SSD1315 driving that panel.
using OledChip = Kvasir::I2C::Chips::Ssd1315<OledConfig>;

/// The OLED as a device on an I2C bus (the engine's presence policy underneath: an absent
/// module is parked after three NAKs and probed every 1..30 s, so a program runs with or
/// without the display). `turn()` from the loop, after the bus's.
template<typename I2c, typename ClockT>
using Oled = Kvasir::I2C::Device<I2c, ClockT, OledChip>;

/// What gfx::MonoFrame draws through: a reference to the device, so the device is a local in
/// main() like any other object and the frame goes straight into its page RAM.
template<typename OledT>
using OledDisplay = Kvasir::I2C::MonoPanelRef<OledT>;

/// The one face the examples use: DejaVu Sans, 14 px, printable ASCII, checked into
/// gfx/fonts. `Sans::Lit<"...">` is checked against it at compile time; `Sans::Line` is
/// composed at run time from checked fragments.
using Sans = gfx::Typeface<mcufont::fonts::Sans14>;

}   // namespace HW
