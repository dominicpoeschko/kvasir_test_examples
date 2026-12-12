#pragma once
// The pin table of Pico2W5500.hpp: included by Board.hpp, after HWConfigCommon.hpp has brought the drivers in (HW::Gpio, the
// chip's pin traits). The board's chip and constants (Pico2W5500.hpp) reach every TU earlier, through kvasir_config.hpp.
#include "HWConfigCommon.hpp"
#include "Pico2W5500.hpp"
#include "pinmaps/PicoBreakout.hpp"

// What is specific to this board beyond the shared checks in Board.hpp.
static_assert(HW::Board::ethSpiInstance != HW::Board::spiInstance,
              "SPI0 is the Ethernet controller's; the loopback header is the other block");
