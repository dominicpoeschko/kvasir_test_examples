// 111_ram_image_check: a RAM_ONLY image that checks its own code while it runs (Kvasir::ImageCheck on a RAM image).
// With IMAGE_CRC on a RAM_ONLY image the build's descriptor covers what must not change in SRAM - the vector table,
// the code, the constants, the RAM functions - and leaves .data out; the same checker as 102_flash_selfcheck walks
// it. A stray write into a constant is what it then finds: one bit of a constant read flipped through the checker's
// test hook (ImageCheck::Test::corruptPasses), then read as it is again.
// Judges itself: RAMIMAGE|DONE|ok=..|fail=..
//
// What it shows
//   - RAM_ONLY and IMAGE_CRC together in add_example / kvasir_executable_variants: cmake/tools/patch_image_crc.py
//     sees the descriptor in SRAM and covers the read-only sections there ("checked in RAM: .vectors .text (left
//     out: .data)" in the build output)
//   - what the descriptor's segments hold: the vector table, code, a constant, a KVASIR_RAM_FUNC_ATTRIBUTES function
//     (input section .ramfunc, which a RAM-only image links into .text) - and not .data, not the descriptor itself,
//     not the RP2350's picobin block behind the vectors (kvasir_chip(IMAGE_CRC_EXCLUDE): picotool seal rewrites
//     it)
//   - Checker<Software<>, EveryTurn<1024>> in the Startup list: the default reader, plain memory - the RP flash
//     readers (Flash::UncachedRead, RpStream) address the XIP window, not SRAM
//   - .data changes while the image runs and the check stays ok
//   - a corruption: one flipped bit of a constant (ImageCheck::Test::corruptPasses(address, n), KVASIR_IMAGE_CRC_TEST,
//     n passes in a row) is a corrupt pass, consecutiveCorrupt() counts them, and the pass after them is an ok pass
//     that ends the count
//   - OnMismatch::PanicAfter<3>: each corrupt pass is one error line with its place in the row (crit only for the
//     one that ends the run, Runtime/Check.hpp's levels), the panic
//     (Panic::Cause::imageCorrupt) would come at the third - which this example only reaches while a debugger has
//     halting debug enabled (CoreDebug: DHCSR.C_DEBUGEN, readable on the RP2350's M33), where the policy reports it
//     and does not panic
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Port/LinkerSymbols.hpp>
#include <kvasir/Runtime/ImageCheck.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

#ifndef KVASIR_RAM_ONLY
    #error "111_ram_image_check must be built RAM_ONLY: it checks an image that runs from SRAM"
#endif

namespace IC = Kvasir::ImageCheck;

// the third corrupt pass in a row is the panic - unless a debugger is attached
template<>
struct Kvasir::ImageCheck::MismatchReaction<Kvasir::Tag::User> {
    using type = IC::OnMismatch::PanicAfter<3>;
};

using ImageCheck = IC::Checker<IC::Software<>, IC::EveryTurn<1024>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         ImageCheck>;

namespace {
// SRAM: RP2040 SRAM_BASE 0x20000000 .. SRAM_END 0x20042000 (RP2040 datasheet md l.1309, l.1321),
// RP2350 .. 0x20082000 (RP2350 datasheet md l.1573, l.1593)
constexpr bool          rp2040   = Kvasir::Chip::part == Kvasir::Chip::Part::rp2040;
constexpr std::uint32_t ramStart = 0x2000'0000U;
constexpr std::uint32_t ramEnd   = rp2040 ? 0x2004'2000U : 0x2008'2000U;

// how long a probe gets to have halting debug enabled for good after it started the image
constexpr auto debuggerWait    = 2s;
constexpr auto debuggerSettled = 200ms;

// A constant nothing but the check reads: in .rodata, so inside the covered image - and writable, the image being
// in RAM. volatile: the compiler must not fold its value into the code.
[[gnu::used]] constinit std::uint32_t const volatile victim{0x600D'C0DEU};

// .data: the program's own state, left out of the check
std::uint32_t volatile dataCounter{0x1234'5678U};

[[KVASIR_RAM_FUNC_ATTRIBUTES]] std::uint32_t ramTwice(std::uint32_t v) {
    KVASIR_RAM_FUNC_MARK();
    return v * 2U;
}

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("RAMIMAGE|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

template<typename T>
std::uint32_t addressOf(T const volatile& object) {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&object));
}

// A linker symbol's address as a run-time value: declared as functions (LinkerSymbols.hpp), two of them never compare
// equal for the compiler - but .after_vectors' start and end do on a chip that puts nothing there.
std::uint32_t addressOf(void (*symbol)()) {
    auto address = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(symbol));
    asm("" : "+r"(address));
    return address;
}

// how many of [first, last) the descriptor's segments hold
[[gnu::noinline]] std::uint32_t covered(std::uint32_t first,
                                        std::uint32_t last) {
    auto const&   d     = ImageCheck::descriptor();
    std::uint32_t bytes = 0;
    for(std::uint32_t i = 0; i != d.count; ++i) {
        std::uint32_t const start = d.segments[i].address;
        std::uint32_t const end   = start + d.segments[i].length;
        auto const          from  = first > start ? first : start;
        auto const          to    = last < end ? last : end;
        if(from < to) { bytes += to - from; }
    }
    return bytes;
}

bool covered(std::uint32_t address) { return covered(address, address + 1) == 1; }

}   // namespace

int main() {
    HW::logBoardBanner();
    auto const&         d     = ImageCheck::descriptor();
    std::uint32_t const want  = d.crc;
    std::uint32_t       bytes = 0;
    bool                inRam = true;
    for(std::uint32_t i = 0; i != d.count; ++i) {
        std::uint32_t const address = d.segments[i].address;
        std::uint32_t const length  = d.segments[i].length;
        bytes += length;
        inRam = inRam && address >= ramStart && address + length <= ramEnd;
        UC_LOG_I("RAMIMAGE|SEGMENT|{}|0x{:08x}|{}", i, address, length);
    }
    UC_LOG_I("RAMIMAGE|DESCRIPTOR|segments={}|bytes={}|crc=0x{:08x}",
             static_cast<std::uint32_t>(d.count),
             bytes,
             want);
    judge(d.magic == IC::Descriptor::magicValue && d.count >= 1,
          "the build patched the descriptor");
    judge(inRam, "every segment lies in SRAM");

    // 1. what is covered, and what is not
    judge(covered(addressOf(&_LINKER_vectors_start_)), "the vector table is covered");
    judge(covered(addressOf(victim)), "a constant is covered");
    auto const code = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(
      static_cast<std::uint32_t (*)(std::uint32_t, std::uint32_t)>(&covered)));
    judge(covered(code & ~1U), "code is covered");
    auto const ramFunction
      = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&ramTwice)) & ~1U;
    judge(covered(ramFunction) && ramTwice(21) == 42, "a RAM function is covered");
    judge(!covered(addressOf(dataCounter)), ".data is left out");
    judge(covered(addressOf(d), addressOf(d) + sizeof(IC::Descriptor)) == 0,
          "the descriptor itself is left out");
    auto const blockStart = addressOf(&_LINKER_INTERN_after_vectors_start_);
    auto const blockEnd   = addressOf(&_LINKER_INTERN_after_vectors_end_);
    if(blockEnd != blockStart) {
        UC_LOG_I("RAMIMAGE|INFO|.after_vectors 0x{:08x}, {} bytes",
                 blockStart,
                 blockEnd - blockStart);
        judge(covered(blockStart, blockEnd) == 0, "the block behind the vectors is left out");
    } else {
        UC_LOG_I("RAMIMAGE|SKIP|nothing behind the vectors on this chip");
    }

    // 2. the checker from the Startup list: one 1 KiB chunk per main-loop turn
    std::uint32_t turns = 0;
    while(ImageCheck::passes() == 0 && turns < 10'000) {
        Startup::run<Kvasir::Hook::MainLoop>();
        ++turns;
    }
    UC_LOG_I("RAMIMAGE|PASS|crc=0x{:08x}|turns={}", ImageCheck::lastCrc(), turns);
    judge(ImageCheck::lastResult() == IC::Result::ok && turns == (bytes + 1023) / 1024,
          "a pass over the running image, one 1 KiB chunk a turn, equals the descriptor");

    // 3. the program's state changes, the image does not
    dataCounter = dataCounter + 1;
    judge(ImageCheck::runPass() == IC::Result::ok, ".data changed, the pass is still ok");

    // 4. a stray write into the image: corrupt passes, counted, each one line from the policy. A probe that started
    // this image drops halting debug while its log session starts (measured on the Feather with the log printer:
    // enabled at the first instruction, off from 4..14 ms, on again from 74..99 ms and then for good), so the
    // debugger step waits until it has been on for DebuggerSettled - bounded, and only on a core that can ask.
    bool debugger = false;
    if(IC::CoreDebug::readable) {
        auto const deadline = Clock::now() + debuggerWait;
        auto       since    = Clock::now();
        while(!debugger && Clock::now() < deadline) {
            if(!IC::CoreDebug::attached()) {
                since = Clock::now();
            } else if(Clock::now() - since >= debuggerSettled) {
                debugger = true;
            }
        }
        if(!debugger) {
            UC_LOG_W("RAMIMAGE|INFO|no debugger kept halting debug enabled for {} within {}",
                     debuggerSettled,
                     debuggerWait);
        }
    }
    // what a stray write does: bit 0 of the constant's first byte, read flipped by the checker's test hook in each of
    // the passes below (KVASIR_IMAGE_CRC_TEST) - the CRC a pass gets is the one of the image with that bit flipped
    IC::Test::corruptPasses(addressOf(victim), debugger ? 3U : 2U);
    judge(ImageCheck::runPass() == IC::Result::corrupt && ImageCheck::consecutiveCorrupt() == 1
            && ImageCheck::lastCrc() != want,
          "one flipped bit of a constant: a corrupt pass");
    judge(ImageCheck::runPass() == IC::Result::corrupt && ImageCheck::consecutiveCorrupt() == 2,
          "the second corrupt pass in a row");
    if(debugger) {
        // the third would be the panic; with halting debug enabled the policy only reports it
        judge(ImageCheck::runPass() == IC::Result::corrupt && ImageCheck::consecutiveCorrupt() == 3,
              "the third in a row under a debugger: reported, no panic");
    } else {
        UC_LOG_I(
          "RAMIMAGE|SKIP|the third corrupt pass: no debugger this core can see, it would be the "
          "panic");
    }
    // the hook's passes are over: the next one reads the constant as it is
    judge(ImageCheck::runPass() == IC::Result::ok && ImageCheck::consecutiveCorrupt() == 0
            && ImageCheck::lastCrc() == want,
          "the bit put back: an ok pass, the count starts again");

    UC_LOG_I("RAMIMAGE|DONE|ok={}|fail={}", ok, fail);
    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();   // the image goes on checking itself
    }
}

template struct Kvasir::Startup::Start<Startup>;
