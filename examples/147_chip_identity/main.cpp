// 147_chip_identity: which chip this image is for, as the chip package states it, and what the silicon says.
// Judges itself: IDENT|DONE|ok=..|fail=..
//
// What it shows
//   - the chip package's identity: Kvasir::Chip::Part / part (chip/rp_common/PinConfig.hpp) and partName
//     (chip/rp2040.hpp, chip/rp2350.hpp), which the package defines from its KVASIR_CHIP_* macros (cmake/chip.cmake
//     kvasir_chip(DEFINITIONS); chip_rp2350's KVASIR_RP2350_MPU picks RP2350A or RP2350B) - no board header names
//     the chip
//   - which KVASIR_CHIP_* macros this TU sees (each tested with `defined()`), judged against Chip::part
//   - SYSINFO.CHIP_ID (revision, part, manufacturer) read through the field API and logged; PART judged against the
//     datasheets of 2026-11, which give the values (RP2350 PART 0x0004 and MANUFACTURER 0x493, RP2040 PART 0x0002;
//     the RP2040 table's MANUFACTURER 0x926 leaves out the stop bit the chip reads 0x927 with: not judged). The
//     REVISION is the stepping, no fact of this example
//   - RP2350: SYSINFO.PACKAGE_SEL (12.15.1.2 Table 1426: 0 = QFN80 = RP2350B, 1 = QFN60 = RP2350A) judged against
//     Chip::part - the run-time check that the CMake choice is the silicon on the board
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <peripherals/SYSINFO.hpp>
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

namespace {
using Kvasir::Chip::Part;
using SysInfo = Kvasir::Peripheral::SYSINFO::Registers<>;

// what the preprocessor sees, as constants (a missing macro is false, never an -Wundef warning)
#ifdef KVASIR_CHIP_RP2040
constexpr bool macroRp2040 = true;
#else
constexpr bool macroRp2040 = false;
#endif
#ifdef KVASIR_CHIP_RP2350
constexpr bool macroRp2350 = true;
#else
constexpr bool macroRp2350 = false;
#endif
#ifdef KVASIR_CHIP_RP2350A
constexpr bool macroRp2350A = true;
#else
constexpr bool macroRp2350A = false;
#endif
#ifdef KVASIR_CHIP_RP2350B
constexpr bool macroRp2350B = true;
#else
constexpr bool macroRp2350B = false;
#endif

constexpr std::string_view nameOf(Part p) {
    switch(p) {
    case Part::rp2040:  return "RP2040";
    case Part::rp2350a: return "RP2350A";
    case Part::rp2350b: return "RP2350B";
    }
    return "?";
}

std::uint32_t ok{};
std::uint32_t fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("IDENT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    UC_LOG_I("IDENT|part={}|partName={}", nameOf(Kvasir::Chip::part), Kvasir::Chip::partName);
    UC_LOG_I("IDENT|macros|RP2040={}|RP2350={}|RP2350A={}|RP2350B={}",
             macroRp2040,
             macroRp2350,
             macroRp2350A,
             macroRp2350B);

    judge(Kvasir::Chip::partName == nameOf(Kvasir::Chip::part), "Chip::partName names Chip::part");
    judge(macroRp2040 == (Kvasir::Chip::part == Part::rp2040),
          "KVASIR_CHIP_RP2040 exactly on the RP2040");
    judge(macroRp2350 == (Kvasir::Chip::part != Part::rp2040),
          "KVASIR_CHIP_RP2350 exactly on an RP2350");
    judge(macroRp2350A == (Kvasir::Chip::part == Part::rp2350a),
          "KVASIR_CHIP_RP2350A exactly on the RP2350A");
    judge(macroRp2350B == (Kvasir::Chip::part == Part::rp2350b),
          "KVASIR_CHIP_RP2350B exactly on the RP2350B");

    auto const id = apply(read(SysInfo::CHIP_ID::revision),
                          read(SysInfo::CHIP_ID::part),
                          read(SysInfo::CHIP_ID::manufacturer));
    UC_LOG_I("IDENT|CHIP_ID|revision={:#x}|part={:#06x}|manufacturer={:#05x}",
             static_cast<std::uint32_t>(get<0>(id)),
             static_cast<std::uint32_t>(get<1>(id)),
             static_cast<std::uint32_t>(get<2>(id)));
    // CHIP_ID's reset values (RP2350 datasheet 12.15.1, RP2040 datasheet 2.20, the releases of 2026-11)
    if constexpr(Kvasir::Chip::part == Part::rp2040) {
        judge(get<1>(id) == 0x0002U, "CHIP_ID.PART is the RP2040's 0x0002");
    } else {
        judge(get<1>(id) == 0x0004U && get<2>(id) == 0x493U,
              "CHIP_ID.PART 0x0004 and MANUFACTURER 0x493: an RP2350");
    }

#ifdef KVASIR_CHIP_RP2350
    auto const packageSel
      = static_cast<std::uint32_t>(get<0>(apply(read(SysInfo::PACKAGE_SEL::package_sel))));
    UC_LOG_I("IDENT|PACKAGE_SEL|package_sel={}|{}",
             packageSel,
             std::string_view{packageSel == 1 ? "QFN60 (RP2350A)" : "QFN80 (RP2350B)"});
    judge(packageSel == (Kvasir::Chip::part == Part::rp2350a ? 1U : 0U),
          "SYSINFO.PACKAGE_SEL is the package of Chip::part");
#endif

    UC_LOG_I("IDENT|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
