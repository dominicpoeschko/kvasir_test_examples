// 91_ram_only_check: a RAM_ONLY image that only looks at itself - the harmless counterpart of
// 72_ram_only_nuke (which erases the whole flash). It checks that it really runs from RAM, started
// the way the J-Link script and the log printer start a RAM image, and counts its loads across the
// printer's resets.
//
// What it shows
//   - RAM_ONLY in add_example(): everything in SRAM (chip/linker/chip_ram_only.ld), no flash region
//   - the start a debugger makes: VTOR = the image's own vector table (the printer's flashRamImage /
//     the script's `w4 0xE000ED08`, and StartUp sets it again), PC and SP in RAM, no interrupt of
//     the previous code left enabled or pending in the NVIC except what this image's Startup enabled
//   - a reset of a RAM image is a reload (the boot ROM would boot flash): `kvasir_bench.py reset`
//     through a printer started with --ram_image downloads the hex again and jumps to it. A counter
//     in .noInit (not in the hex) survives the reload and counts them.
//   - the flash is not touched: its first word is logged before and stays what it was
//
// One `RAMONLY|CHECK|name|measured|expected|ok/FAIL` line per check, `RAMONLY|DONE|...` at the end.
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Port/LinkerSymbols.hpp>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
// SRAM: RP2040 SRAM_BASE 0x20000000 .. SRAM_END 0x20042000 (RP2040 datasheet md l.1309, l.1321),
// RP2350 .. 0x20082000 (RP2350 datasheet md l.1573, l.1593)
constexpr bool          rp2040   = Kvasir::Chip::part == Kvasir::Chip::Part::rp2040;
constexpr std::uint32_t ramStart = 0x2000'0000U;
constexpr std::uint32_t ramEnd   = rp2040 ? 0x2004'2000U : 0x2008'2000U;
// VTOR 0xE000ED08, NVIC_ISER 0xE000E100, NVIC_ISPR 0xE000E200, NVIC_ICPR 0xE000E280 (Armv6-M ARM
// DDI0419E md l.8540, l.9256-9262; Armv8-M DDI0553B.y md l.67150-67167): one word on the M0+, the
// RP2350's 52 IRQs in two
constexpr std::uintptr_t vtor      = 0xE000'ED08U;
constexpr std::uintptr_t iser      = 0xE000'E100U;
constexpr std::uintptr_t ispr      = 0xE000'E200U;
constexpr std::uintptr_t icpr      = 0xE000'E280U;
constexpr std::uint32_t  nvicWords = rp2040 ? 1 : 2;
constexpr std::uintptr_t xip       = 0x1000'0000U;   // the flash, through XIP

struct Loads {
    static constexpr std::uint32_t magicValue = 0x4A8E'10ADU;
    std::uint32_t                  magic;
    std::uint32_t                  count;
    std::uint32_t                  flashWord;   // the flash's first word at the series' first load
};

// .noInit is not in the hex: a reload by the printer leaves it as it was
[[gnu::section(".noInit")]] Loads volatile loads;

std::uint32_t ok{};
std::uint32_t failed{};

std::uint32_t word(std::uintptr_t address) { return Kvasir::Memory::load<std::uint32_t>(address); }

void writeWord(std::uintptr_t address,
               std::uint32_t  value) {
    Kvasir::Memory::store<std::uint32_t>(address, value);
}

void check(std::string_view name,
           std::uint32_t    measured,
           bool             pass,
           std::string_view expected) {
    if(pass) {
        ++ok;
        UC_LOG_I("RAMONLY|CHECK|{}|{:#010x}|{}|ok", name, measured, expected);
    } else {
        ++failed;
        UC_LOG_E("RAMONLY|CHECK|{}|{:#010x}|{}|FAIL", name, measured, expected);
    }
}

bool inRam(std::uint32_t a) { return a >= ramStart && a < ramEnd; }
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

int main() {
    HW::logBoardBanner();
    // A different flash image in between (its first word, the initial SP, differs) starts a new
    // series: the count is of loads of this image over the same flash.
    auto const flashAtStart = word(xip);
    if(loads.magic != Loads::magicValue || loads.flashWord != flashAtStart) {
        loads.magic     = Loads::magicValue;
        loads.count     = 0;
        loads.flashWord = flashAtStart;
    }
    loads.count = loads.count + 1;
    UC_LOG_I("91_ram_only_check: load {} of this image since it was first loaded", loads.count);

    auto const table
      = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&_LINKER_vectors_start_));
    check("vector_table_in_ram", table, inRam(table), "SRAM");
    check("vtor", word(vtor), word(vtor) == table, "the image's own table");
    auto const pc = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&inRam));
    check("code_in_ram", pc, inRam(pc), "SRAM");
    std::uint32_t sp{};
    asm volatile("mov %0, sp" : "=r"(sp));
    check("sp_in_ram", sp, inRam(sp), "SRAM");
    // the reset vector the script and the printer jump to: word 1 of the table, ResetISR in RAM
    check("reset_vector_in_ram", word(table + 4), inRam(word(table + 4) & ~1U), "SRAM");
    // Nothing pending from the code that ran before (e.g. the boot ROM's USB IRQ from BOOTSEL). A
    // pending bit is either latched (a leftover: cleared by a write to ICPR, it stays clear) or the
    // line of a source that asserts it right now - a level IRQ is pending again at once after the
    // clear (Armv6-M ARM DDI0419E B3.4.1, md l.9185-9195; Armv8-M DDI0553B.y IWTFS, md l.13829).
    // Such sources are state, not leftovers: the inter-core FIFOs (FirstInitStep resets core 1
    // into the boot ROM, which writes core 0's FIFO), the RP2040's XIP_IRQ (the boot path leaves the
    // SSI on with its TX FIFO empty and IMR 0x3F), the RP2350's POWMAN_IRQ_TIMER (an always-on
    // alarm an earlier image left set). So the check clears what is pending and counts only what
    // does not come back.
    for(std::uint32_t w = 0; w != nvicWords; ++w) {
        auto const pending = word(ispr + 4 * w);
        writeWord(icpr + 4 * w, pending);
        // the read right after the clear comes before the line is sampled again: a FIFO IRQ is
        // back within 1 ms, not at the next read
        auto const until = Clock::now() + 1ms;
        while(Clock::now() < until) {}
        auto const asserted = word(ispr + 4 * w);
        UC_LOG_I("RAMONLY|INFO|nvic pending[{}] {:#010x}, asserted by their sources {:#010x}",
                 w,
                 pending,
                 asserted);
        // The RP2040's XIP_IRQ (6) is asserted (SSI ISR.TXEIS read 1 on a Pico) but did not pend
        // again after the clear, not even 50 ms later: left out by name.
        constexpr std::uint32_t exempt   = rp2040 ? 1U << 6 : 0U;
        auto const              leftover = pending & ~asserted & ~(w == 0 ? exempt : 0U);
        check(w == 0 ? "nvic_leftover" : "nvic_leftover_hi",
              leftover,
              leftover == 0,
              "0: only lines their sources assert");
    }
    UC_LOG_I("RAMONLY|INFO|nvic enabled {:#010x}", word(iser));
    check("flash_untouched",
          word(xip),
          word(xip) == flashAtStart,
          "its first word at this boot's start");

    UC_LOG_I("RAMONLY|DONE|loads={}|ok={}|failed={}", loads.count, ok, failed);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
