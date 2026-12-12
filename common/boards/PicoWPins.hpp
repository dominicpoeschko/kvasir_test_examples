#pragma once
// The pin table of PicoW.hpp: included by Board.hpp, after HWConfigCommon.hpp has brought the drivers in (HW::Gpio, the
// chip's pin traits). The board's chip and constants (PicoW.hpp) reach every TU earlier, through kvasir_config.hpp.
#include "HWConfigCommon.hpp"
#include "PicoW.hpp"
#include "pinmaps/PicoRadio.hpp"
