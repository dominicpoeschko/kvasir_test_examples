#pragma once
// The pin table of Pico2W.hpp: included by Board.hpp, after HWConfigCommon.hpp has brought the drivers in (HW::Gpio, the
// chip's pin traits). The board's chip and constants (Pico2W.hpp) reach every TU earlier, through kvasir_config.hpp.
#include "HWConfigCommon.hpp"
#include "Pico2W.hpp"
#include "pinmaps/PicoRadio.hpp"
