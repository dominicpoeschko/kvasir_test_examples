# 79_spi_display_pack

The Pimoroni Pico Display Pack (PIM543): a 1.14" 240 x 135 IPS panel with a Sitronix ST7789V on
4-wire SPI, four buttons and an RGB LED, stacked on a Pico-footprint board (Pico, Pico W, Pico 2,
Pico 2 W). Colour bars at boot; button B, X or Y fills the screen in shades of red, green or blue
as fast as the bus takes it and logs the fills a second; A goes back to the bars. The LED shows the
mode (white for the bars).

## What it shows

- **`Kvasir::St7789::Panel`** (`kvasir_devices/src/kvasir/Devices/Display/St7789.hpp`): the DCS
  panel driver with the ST7789V's chip policy - the same state machine the CO5300 and ST77916 run
  on over QSPI (defender_display): bring-up script, window, blit, fill, a retry after a bus fault.
- **`Kvasir::Display::SpiDcsBus`** (`Display/SpiDcsBus.hpp`): a DCS panel on the queued SPI master.
  One request is one command: D/C low for the command byte, high for its parameters, flipped
  between the two phases inside one chip select. Pixels go by DMA straight from memory; a fill is
  16-bit frames of one repeated pixel, with no buffer.
- **A bus of the example's own**: the pack's pins are the pack's (SPI0 on GP16..20), not the
  board's SPI header, so the SPI config, its DMA and the pins are in `main.cpp`.
- **A module with no MISO and its reset on RUN**: nothing can be read back (no id check), and the
  init script's SWRESET is the reset.

## Wiring

The pack on the board's headers, nothing else. Pins (from the pack's schematic,
`~/datasheeds/other/Pico_Display_Pack_Schematic.md`):

| Signal | GPIO |
|---|---|
| LCD D/C, CS, SCK, MOSI | GP16, GP17, GP18 (SPI0 SCK), GP19 (SPI0 TX) |
| backlight enable | GP20 (high = on) |
| buttons A, B, X, Y | GP12, GP13, GP14, GP15 (to GND; the pad pull-ups are on) |
| LED red, green, blue | GP6, GP7, GP8 (common anode: low = lit) |

GP16..19 are the W5500's SPI0 on the c001 breakout (`pico2_w5500`): build it for a bare Pico 2 W
(`pico2_w`) or Pico instead. It builds for the Feather too, but the pack does not fit it.

## Not checked on hardware yet (2026-09-26)

The pack has not been on the bench. The window offsets (column 40, row 53), the inversion and
MADCTL come from Pimoroni's driver, not from a data sheet: if the picture is shifted, mirrored or
in negative colours, those four lines in `PackPanel` are where to look. The write clock is the
ST7789V's 15 MHz (TSCYCW >= 66 ns, data sheet v1.3); the log line at boot says what clk_peri
divides it to.
