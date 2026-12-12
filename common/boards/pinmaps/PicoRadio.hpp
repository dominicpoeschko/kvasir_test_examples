#pragma once

// The pin table of a Pico W-shaped board: the Pico 2 W (Pico2W.hpp) and the Pico W
// (PicoW.hpp) share it. Included by those board headers after HWConfigCommon.hpp (it needs
// HW::Gpio); never by an example.
//
// The Pico pinout with the CYW43439 radio on GPIO23 (WL_REG_ON), GPIO24 (the shared DATA /
// host-wake line), GPIO25 (CS) and GPIO29 (CLK). The board LED is on the radio (WL_GPIO0),
// not on a GPIO: the net examples drive it through the driver (eth.led()), the others expect
// an LED on GPIO22. GPIO29 is the radio's clock, so there is no A3 here. Board.hpp checks
// every fact below against the chip package.
namespace HW::Pin {
using led      = Gpio<22>;   // an external LED: the on-board one is the radio's
using neopixel = Gpio<2>;

using sda = Gpio<4>;   // I2C0
using scl = Gpio<5>;

using uart_tx = Gpio<0>;   // UART0
using uart_rx = Gpio<1>;

using spi_sck  = Gpio<10>;   // SPI1
using spi_mosi = Gpio<11>;
using spi_miso = Gpio<12>;
using spi_cs   = Gpio<13>;
using spi_cs2  = Gpio<14>;

// Analog inputs: ADC channels 0..2, in this order (Board.hpp checks AdcPins). GPIO29,
// channel 3, is the radio's clock.
using a0 = Gpio<26>;
using a1 = Gpio<27>;
using a2 = Gpio<28>;

using AdcPins = brigand::list<a0, a1, a2>;

using button = Gpio<16>;   // a push button to GND

using enc_a  = Gpio<6>;   // one group of eight
using enc_b  = Gpio<7>;
using enc_sw = Gpio<3>;

using onewire = Gpio<9>;

using pwm_out = Gpio<14>;   // the counter input is a B pin on another slice
using pwm_in  = Gpio<13>;

using clk_out = Gpio<21>;   // GPOUT0

using pio_out0 = Gpio<10>;
using pio_out1 = Gpio<11>;
using pio_out2 = Gpio<12>;
using pio_out3 = Gpio<13>;

// The enables of two I2C bridges (171_i2c_bridge, 172_i2c_bridge_switched): GPIO8 and 15.
using bridge_en  = Gpio<8>;
using bridge_en2 = Gpio<15>;

// A wired Ethernet module beside the radio (220_ch390_net_hello): the Pico's SPI0 pins, the four the W5500
// breakout has its controller on (pinmaps/PicoBreakout.hpp), without a reset line. The radio stays the net
// examples' link; GPIO16 is also `button`, which no example uses together with the module.
using eth_miso = Gpio<16>;
using eth_cs   = Gpio<17>;
using eth_sck  = Gpio<18>;
using eth_mosi = Gpio<19>;

// The radio (the net examples' link).
using wl_on   = Gpio<23>;   // WL_REG_ON: power
using wl_data = Gpio<24>;   // the half-duplex data line, also the host-wake IRQ
using wl_cs   = Gpio<25>;
using wl_clk  = Gpio<29>;

// The link's pins as one type, for Net.hpp: its radio branch reads `Pins::wl_*` off
// this, its W5500 branch `Pins::eth_*`, and only the branch Board::Wifi selects is ever
// instantiated - which is what lets a radio board have no eth_* names at all.
struct LinkPins {
    using wl_on   = Pin::wl_on;
    using wl_data = Pin::wl_data;
    using wl_cs   = Pin::wl_cs;
    using wl_clk  = Pin::wl_clk;
};
}   // namespace HW::Pin
