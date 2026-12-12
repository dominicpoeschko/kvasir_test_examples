#pragma once
// The second translation unit's functions (second.cpp), called from main.cpp on both cores.
#include <cstdint>

namespace Second {
// toggles the LED and counts it; returns the number of toggles so far
std::uint32_t toggleLed();

// logs a line from this TU and returns 3 * round + 1 (a value main checks: the call really reached this TU)
std::uint32_t logRound(std::uint32_t round);

// adds 1 to the shared counter n times (a read-modify-write: on the RP2040 a call into the libatomic stand-in the
// main TU defines, under the cross-core lock)
void          addMany(std::uint32_t n);
std::uint32_t shared();

// the address of the chip's per-image data as this TU sees it (RP2350: the IMAGE_DEF block, RP2040: .boot2)
std::uintptr_t perImageData();
}   // namespace Second
