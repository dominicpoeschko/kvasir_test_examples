#pragma once

// The pin table of the Adafruit Feather RP2350 (FeatherRp2350.hpp), also used by the
// invented RP2350B board (Rp2350bGeneric.hpp) so that the two read the same and an example
// that moves between them changes nothing. Included by those board headers after
// HWConfigCommon.hpp (it needs HW::Gpio); never by an example.
//
// Two groups differ between the A and the B variant, and the board header states them
// before including this file:
//
//   HW::PinMap::FirstAdcGpio  the GPIO of A0; A1..A3 follow it. 26 on the A variant (ADC
//                             channels 0..3 on GPIO 26..29), 40 on the B variant (its eight
//                             channels are GPIO 40..47).
//   HW::PinMap::NeopixelGpio  21 on the Feather; 37 on the B board, above the 32 pins a PIO
//                             state machine sees from GPIOBASE 0 (76_ws2812_gpio37).
//
// Board.hpp checks every fact below against the chip package.
namespace HW::Pin {
// On-board parts.
using led      = Gpio<7>;                      // red LED, active high
using neopixel = Gpio<PinMap::neopixelGpio>;   // WS2812 RGB LED

// STEMMA QT / Qwiic connector: I2C1.
using sda = Gpio<2>;
using scl = Gpio<3>;

// "TX" / "RX" header pins: UART0.
using uart_tx = Gpio<0>;
using uart_rx = Gpio<1>;

// "SCK" / "MO" / "MI" header pins: SPI0.
using spi_sck  = Gpio<22>;
using spi_mosi = Gpio<23>;
using spi_miso = Gpio<20>;

// Analog inputs A0..A3: ADC channels 0..3, in this order (Board.hpp checks AdcPins).
using a0 = Gpio<PinMap::firstAdcGpio>;
using a1 = Gpio<PinMap::firstAdcGpio + 1>;
using a2 = Gpio<PinMap::firstAdcGpio + 2>;
using a3 = Gpio<PinMap::firstAdcGpio + 3>;

using AdcPins = brigand::list<a0, a1, a2, a3>;

// Digital header pins.
using d5  = Gpio<5>;
using d6  = Gpio<6>;
using d9  = Gpio<9>;
using d10 = Gpio<10>;
using d11 = Gpio<11>;
using d12 = Gpio<12>;
using d13 = Gpio<13>;
using d24 = Gpio<24>;
using d25 = Gpio<25>;

// The examples that want a push button expect one between D5 and GND; the pin's internal
// pull-up does the rest. (The board's BOOT button is not a plain GPIO.)
using button = d5;

// A rotary encoder with a push switch (20_encoder_menu): A, B and the switch to GND on
// D9, D10, D11. One group of eight GPIOs, so one GpioIrq serves them.
using enc_a  = d9;
using enc_b  = d10;
using enc_sw = d11;

// A 1-Wire bus (21_onewire_ds18b20): the data line on D6, with a 4.7 k pull-up to 3V3.
using onewire = d6;

// A PWM output and a PWM counter input on different slices (32_pwm_measure_duty): D10
// jumpered to D9. Only a B pin can be a counter input, and the two must not share a slice.
using pwm_out = d10;
using pwm_in  = d9;

// A chip select for an SPI device on the SPI header (54..56): D25, the same pin the
// W5500 examples use for theirs.
using spi_cs  = d25;
using spi_cs2 = d24;   // a second device on the same bus (54)

// A clock output (42_clock_gpout): D13 carries GPOUT0.
using clk_out = d13;

// Four PIO outputs (40_pio_squarewave): D10..D13.
using pio_out0 = d10;
using pio_out1 = d11;
using pio_out2 = d12;
using pio_out3 = d13;

// The enables of two I2C bridges (171_i2c_bridge, 172_i2c_bridge_switched): D12 and D13, the
// PIO outputs' pins. On the i2c bench they drive no buffer; wire nothing else to them then.
using bridge_en  = d12;
using bridge_en2 = d13;

// A W5500 Ethernet module (26..31, net_*) on the SPI header, chip select on D25 and
// reset on D24. The module's INT line is not used.
using eth_sck  = spi_sck;
using eth_mosi = spi_mosi;
using eth_miso = spi_miso;
using eth_cs   = d25;
using eth_rst  = d24;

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
