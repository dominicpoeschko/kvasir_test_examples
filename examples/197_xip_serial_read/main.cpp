// 197_xip_serial_read: XipReadMode::apply() on the serial 03h read the RP2350's boot ROM leaves behind after it has
// loaded a RAM image from flash. 03h has no dummy cycles and is rated for a slow clock only (fR, 50 MHz on a
// W25Q128JV), apply() writes the full-clock timing: it turns 03h into 0Bh Fast Read (8 dummy clocks, rated for the
// full SPI clock). This RAM image puts the QMI into that boot ROM state itself (a probe-started RAM image inherits the
// mode of the flash image that ran before), reads the first 1 KiB of flash through the uncached XIP window in 03h at a
// slow clock (the reference), in 03h at the full timing (what an image ran on before), and after apply().
// Judges itself: XIPSERIAL|DONE|ok=..|fail=..
#include "Board.hpp"

#include <array>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

#ifndef KVASIR_RAM_ONLY
    #error "197_xip_serial_read must be built RAM_ONLY: it changes the flash read mode"
#endif

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using ReadMode = Kvasir::Flash::XipReadMode;
using QMI      = ReadMode::QMI;

constexpr std::size_t words = 256;   // 1 KiB from flash offset 0
using Buffer                = std::array<std::uint32_t, words>;

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("XIPSERIAL|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

struct Mode {
    std::uint32_t rfmt;
    std::uint32_t rcmd;
};

// the QMI's read format and command as they are (whole-register snapshots)
Mode mode() {
    return {Kvasir::Register::readWhole(QMI::M0_RFMT::FULLREGISTER),
            Kvasir::Register::readWhole(QMI::M0_RCMD::FULLREGISTER)};
}

// Every transfer one uncached word: each load is its own QMI transfer, byte 0 of it the first byte out.
void readFlash(Buffer& out) {
    for(std::size_t i = 0; i != words; ++i) {
        out[i] = Kvasir::Memory::load<std::uint32_t>(ReadMode::xipNoCacheBase + 4U * i);
    }
}

// The boot ROM's state after a RAM image load: the flash out of continuous mode (flash_exit_xip), serial 03h with
// the 8-bit command only (M0_RFMT's reset value, RP2350 datasheet Table 1407), at `timing`. Nothing in this image
// fetches from flash, so the QMI is idle here.
void serial03h(Kvasir::Flash::XipDisabler& xip,
               std::uint32_t               timing) {
    Kvasir::Core::IrqGuard const guard{};
    xip.disable();
    Kvasir::Register::writeWhole(QMI::M0_TIMING::FULLREGISTER, timing);
    Kvasir::Register::writeWhole(QMI::M0_RFMT::FULLREGISTER, ReadMode::rfmtSerial03h);
    Kvasir::Register::apply(
      Kvasir::Register::write(QMI::M0_RCMD::prefix,
                              Kvasir::Register::value<ReadMode::commandRead03h>()),
      Kvasir::Register::write(QMI::M0_RCMD::suffix, Kvasir::Register::value<0U>()));
    Kvasir::Core::dsb();
}

struct Diff {
    std::uint32_t bytes;
    std::uint32_t firstOfWord;   // of them byte 0 of a word, the first byte of its transfer
};

Diff differ(Buffer const& a,
            Buffer const& b) {
    Diff d{};
    for(std::size_t i = 0; i != words; ++i) {
        for(unsigned byte = 0; byte != 4; ++byte) {
            if(((a[i] ^ b[i]) >> (8U * byte) & 0xFFU) != 0) {
                ++d.bytes;
                if(byte == 0) { ++d.firstOfWord; }
            }
        }
    }
    return d;
}

Buffer reference{};
Buffer fast03h{};
Buffer applied{};
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const fullTiming = ReadMode::currentTiming();   // what peripheryClockInit() wrote
    Mode const atStart    = mode();
    UC_LOG_I("XIPSERIAL|START|M0_TIMING 0x{:08x}|M0_RFMT 0x{:08x}|M0_RCMD 0x{:08x}",
             fullTiming,
             atStart.rfmt,
             atStart.rcmd);

    Kvasir::Flash::XipDisabler xip{};

    // 1. the reference: 03h at the clk_ref timing (clkdiv 4: 37.5 MHz at 150 MHz, below fR)
    serial03h(xip, ReadMode::timingAtClkRef);
    readFlash(reference);
    std::uint32_t blank = 0;
    for(auto const w : reference) {
        if(w == 0xFFFF'FFFFU) { ++blank; }
    }
    UC_LOG_I("XIPSERIAL|REFERENCE|first words 0x{:08x} 0x{:08x}|{} of {} words erased",
             reference[0],
             reference[1],
             blank,
             words);
    judge(blank != words, "the flash holds data to compare (not erased)");

    // 2. 03h at the full timing, what apply() left alone before: how many first bytes come out wrong depends on the
    // part and the board - informative, not judged
    serial03h(xip, fullTiming);
    readFlash(fast03h);
    Diff const before = differ(reference, fast03h);
    UC_LOG_I("XIPSERIAL|03H_FULL_TIMING|{} of {} bytes differ, {} of them byte 0 of a word",
             before.bytes,
             4 * words,
             before.firstOfWord);

    // 3. apply(): 03h becomes 0Bh, the reads equal the reference
    serial03h(xip, ReadMode::timingAtClkRef);
    {
        Kvasir::Core::IrqGuard const guard{};
        ReadMode::apply(fullTiming);
    }
    Mode const after = mode();
    UC_LOG_I("XIPSERIAL|APPLIED|M0_TIMING 0x{:08x}|M0_RFMT 0x{:08x}|M0_RCMD 0x{:08x}",
             ReadMode::currentTiming(),
             after.rfmt,
             after.rcmd);
    judge(after.rfmt == ReadMode::rfmtSerial0Bh
            && (after.rcmd & ReadMode::prefixMask) == ReadMode::commandFastRead0Bh,
          "apply() turned 03h into 0Bh (M0_RFMT 0x00021000, prefix 0x0b)");
    judge(ReadMode::currentTiming() == fullTiming, "apply() wrote the full timing");
    readFlash(applied);
    Diff const fixed = differ(reference, applied);
    UC_LOG_I("XIPSERIAL|0BH_FULL_TIMING|{} of {} bytes differ", fixed.bytes, 4 * words);
    judge(fixed.bytes == 0, "0Bh at the full timing reads what 03h reads at the slow one");

    // 4. a second apply() (Flash::XipDisabler::enable() calls it after every flash write) changes nothing
    {
        Kvasir::Core::IrqGuard const guard{};
        ReadMode::apply(fullTiming);
    }
    Mode const again = mode();
    judge(again.rfmt == after.rfmt && again.rcmd == after.rcmd,
          "a second apply() leaves 0Bh as it is");
    readFlash(applied);
    judge(differ(reference, applied).bytes == 0, "and still reads right");

    UC_LOG_I("XIPSERIAL|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

// the reset entry and vector table
template struct Kvasir::Startup::Start<Startup>;
