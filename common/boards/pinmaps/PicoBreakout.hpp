#pragma once

// The pin table of a Pico-shaped board on the c001 breakout with a W5500 on SPI0: the Pico 2
// (Pico2W5500.hpp) and the original Pico (Pico.hpp) share it, since the two boards are
// pin-compatible. Included by those board headers after HWConfigCommon.hpp (it needs
// HW::Gpio); never by an example.
//
// The Feather's header parts are mapped onto free Pico GPIOs so that every example builds
// and runs here too: the NeoPixel becomes an external WS2812 data pin, the button, encoder
// and 1-Wire line are free GPIOs, and the SPI loopback moves to SPI1 because SPI0 is the
// Ethernet controller's. Board.hpp checks every fact below against the chip package.
namespace HW::Pin {
using led      = Gpio<25>;   // the Pico's LED (not a W: those have it on the radio)
using neopixel = Gpio<2>;    // an external WS2812 strip's data line

// I2C0 on GPIO4/5.
using sda = Gpio<4>;
using scl = Gpio<5>;

// UART0 on GPIO0/1.
using uart_tx = Gpio<0>;
using uart_rx = Gpio<1>;

// SPI1 for the loopback example: SPI0 is the Ethernet controller's.
using spi_sck  = Gpio<10>;
using spi_mosi = Gpio<11>;
using spi_miso = Gpio<12>;

// Analog inputs: ADC channels 0..3, in this order (Board.hpp checks AdcPins).
using a0 = Gpio<26>;
using a1 = Gpio<27>;
using a2 = Gpio<28>;
using a3 = Gpio<29>;   // VSYS / 3 on a Pico

using AdcPins = brigand::list<a0, a1, a2, a3>;

using button = Gpio<22>;   // a push button to GND

// Encoder A, B and switch to GND: GPIO6, 7 and 3, one group of eight.
using enc_a  = Gpio<6>;
using enc_b  = Gpio<7>;
using enc_sw = Gpio<3>;

using onewire = Gpio<9>;   // with a 4.7 k pull-up to 3V3

// A PWM output (GPIO14) jumpered to a PWM counter input (GPIO13): a B pin on another slice.
using pwm_out = Gpio<14>;
using pwm_in  = Gpio<13>;

// A chip select for an SPI device on the SPI1 header pins (54..56): GPIO13.
using spi_cs  = Gpio<13>;
using spi_cs2 = Gpio<14>;   // a second device on the same bus (54)

// A clock output (42_clock_gpout): GPIO21 carries GPOUT0.
using clk_out = Gpio<21>;

// Four PIO outputs (40_pio_squarewave): GPIO10..13 (the SPI1 header pins, unused then).
using pio_out0 = Gpio<10>;
using pio_out1 = Gpio<11>;
using pio_out2 = Gpio<12>;
using pio_out3 = Gpio<13>;

// The enables of two I2C bridges (171_i2c_bridge, 172_i2c_bridge_switched): GPIO8 and 15.
using bridge_en  = Gpio<8>;
using bridge_en2 = Gpio<15>;

// The W5500 on SPI0: MISO GPIO16, CS GPIO17, SCK GPIO18, MOSI GPIO19, RST GPIO20.
using eth_miso = Gpio<16>;
using eth_cs   = Gpio<17>;
using eth_sck  = Gpio<18>;
using eth_mosi = Gpio<19>;
using eth_rst  = Gpio<20>;

// The link's pins as one type, for Net.hpp: its W5500 branch reads `Pins::eth_*` off
// this, its radio branch `Pins::wl_*`, and only the branch Board::Wifi selects is ever
// instantiated - which is what lets a W5500 board have no wl_* names at all.
struct LinkPins {
    using eth_sck  = Pin::eth_sck;
    using eth_mosi = Pin::eth_mosi;
    using eth_miso = Pin::eth_miso;
    using eth_cs   = Pin::eth_cs;
    using eth_rst  = Pin::eth_rst;
};
}   // namespace HW::Pin
