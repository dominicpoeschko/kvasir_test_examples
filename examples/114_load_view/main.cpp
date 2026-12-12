// 114_load_view: an initialised RAM section that no CMake list names reaches the flash image, because the flash
// artefacts are cut from the ELF's load view.
//
// What it shows
//   - loadViewWords lives in .load_view_check, a section of this example's own linker fragment (load_view.ld:
//     INSERT AFTER .data, the load image right after .data's in flash). Nothing in the SDK or the chip package knows
//     the name: _flash.hex / .bin / .uf2 carry it because the linker loads it (Kvasir_SDK cmake/tools/elf_image.py).
//     With the old section-name list it built green and shipped without those bytes.
//   - the load image is read where it was flashed, then copied to its RAM address by main() itself (no startup code
//     knows the section), and both copies are compared with the initialisers
//
// Judged by the device itself: `LOADVIEW|DONE|ok=3|fail=0`.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

extern "C" {
// load_view.ld: where the section runs (RAM) and where its load image is (flash)
extern std::byte _LINKER_load_view_check_start_;
extern std::byte _LINKER_load_view_check_end_;
extern std::byte _LINKER_load_view_check_load_;
}

namespace {
constexpr std::array<std::uint32_t, 4> expected{0x4B56'4C56U,
                                                0x0102'0304U,
                                                0xA5A5'A5A5U,
                                                0x5A5A'5A5AU};

[[gnu::section(".load_view_check"),
  gnu::used]] constinit std::array<std::uint32_t, 4> loadViewWords{expected};

std::uint32_t ok{};
std::uint32_t failed{};

void count(bool             pass,
           std::string_view what) {
    if(pass) {
        ++ok;
        return;
    }
    ++failed;
    UC_LOG_E("LOADVIEW|FAIL|{}", what);
}
}   // namespace

int main() {
    HW::logBoardBanner();
    std::byte*       to   = &_LINKER_load_view_check_start_;
    std::byte const* end  = &_LINKER_load_view_check_end_;
    std::byte const* load = &_LINKER_load_view_check_load_;
    // the linker's symbols are distinct objects to the compiler: hide them from it
    asm("" : "+r"(to), "+r"(end), "+r"(load));
    auto const size = static_cast<std::size_t>(end - to);
    UC_LOG_I("114_load_view: {} bytes, load image at {:#010x}, run at {:#010x}",
             size,
             reinterpret_cast<std::uintptr_t>(load),
             reinterpret_cast<std::uintptr_t>(to));

    count(size == sizeof(expected), "size");
    count(std::memcmp(load, expected.data(), sizeof(expected)) == 0, "load image in flash");
    std::memcpy(to, load, size);
    count(loadViewWords == expected, "copy in RAM");

    UC_LOG_I("LOADVIEW|DONE|ok={}|fail={}", ok, failed);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
