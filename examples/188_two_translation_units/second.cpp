// 188_two_translation_units: the second TU. It includes the board header (and with it chip/chip.hpp) and every driver
// (chip/drivers.hpp), but not kvasir/StartUp/StartUp.hpp: that is the main TU's header alone. Everything here links
// next to main.cpp's copy of the same headers - one image, two TUs.
#include "second.hpp"

#include "Board.hpp"

#include <atomic>
#include <chip/drivers.hpp>
#include <cstdint>

namespace {
std::atomic<std::uint32_t> toggles{0};
std::atomic<std::uint32_t> counter{0};
}   // namespace

namespace Second {
std::uint32_t toggleLed() {
    apply(toggle(HW::Pin::led{}));
    return toggles.fetch_add(1, std::memory_order_relaxed) + 1;
}

std::uint32_t logRound(std::uint32_t round) {
    UC_LOG_I("TWO|second TU|round {}|on core {}", round, Kvasir::Sio::cpuId());
    return (3 * round) + 1;
}

void addMany(std::uint32_t n) {
    for(std::uint32_t i = 0; i != n; ++i) { counter.fetch_add(1, std::memory_order_relaxed); }
}

std::uint32_t shared() { return counter.load(std::memory_order_relaxed); }

std::uintptr_t perImageData() {
#ifdef KVASIR_CHIP_RP2040
    return reinterpret_cast<std::uintptr_t>(Kvasir::Startup::secondStageBootloader.data());
#else
    return reinterpret_cast<std::uintptr_t>(Kvasir::Startup::imageDef.data());
#endif
}
}   // namespace Second
