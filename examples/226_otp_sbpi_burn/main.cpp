// 226_otp_sbpi_burn: the raw burn of an OTP row through the OTP block's SBPI bridge, below the boot ROM
// (Kvasir::Otp::burnBySbpi, chip_rp_common OtpAccess.hpp / OtpSbpi.hpp), and what burnBySbpi leaves to its caller: the
// page's locks, the word, the read-back.
//
// DRY BY DEFAULT: a burn is irreversible. As built the example burns nothing: it reads the row, judges the locks and
// logs what it would burn. With `burn` below set to true it burns one bit of row 0xf00 (the first row of page 60, the
// last user page; the row's lowest bit not set yet) - one bit of the chip's OTP for good, a further one each run.
//
// What it shows
//   - Kvasir::Otp::burnBySbpi(row, word, SbpiDpcr): the boot ROM's raw programming sequence (varm_otp.c) with the DAP's
//     DPCR the caller picks: SbpiDpcr::rom as the ROM's own write, SbpiDpcr::bitRepairOff for a row whose two flags
//     are set. Interrupts masked from prepare to cleanup; a burn ORs bits in and never clears one
//   - the caller's part: the page writable for Secure code - PAGE60_LOCK1's LOCK_S (the majority of its three copies,
//     read through the raw window: readLockRowsByWindow()) and SW_LOCK60's SEC (softLockSecure()) both READ_WRITE -,
//     the word = the row as it is plus the new bit, and the read-back through otp_access (readRaw())
//
// Judges itself: SBPI|DONE|ok=..|failed=..
#include "Board.hpp"
#include "Periodic.hpp"

#include <bit>
#include <chip/rp_common/OtpAccess.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using Clock = HW::TimerClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using namespace std::chrono_literals;

// false: nothing is burnt. true: one bit of row 0xf00 for good, on every run (see the header).
constexpr bool burn = false;

// page 60, the last user page: rows 0xf00-0xf3f, its PAGE60_LOCK1 row at 0xff9. Pages 3 to 60 are free for user
// content, 0, 1 and 61 to 63 are Raspberry Pi's - 61 holds the OTP access keys, 62 and 63 the locks (RP2350
// datasheet 13.10, 13.5.2)
constexpr std::size_t   page = 60;
constexpr std::uint16_t row  = static_cast<std::uint16_t>(page * 64U);
constexpr std::uint16_t lockRow1
  = static_cast<std::uint16_t>(Kvasir::Otp::lockRowsFirst + (2U * page) + 1U);
static_assert(row == 0x0F00 && lockRow1 == 0x0FF9,
              "page 60: rows 0xf00-0xf3f, PAGE60_LOCK1 at 0xff9 (RP2350 datasheet 13.10)");

// LOCK_S of a PAGEn_LOCK1 row: bits 1:0 of the bitwise majority of its three copies (bits 7:0, R1 15:8, R2 23:16:
// "3-way majority vote encoding", RP2350 datasheet 13.10). 0 READ_WRITE, 1 READ_ONLY, 2 and 3 INACCESSIBLE.
constexpr std::uint32_t lockSecure(std::uint32_t lock1) {
    std::uint32_t const a = lock1 & 0xFFU;
    std::uint32_t const b = (lock1 >> 8U) & 0xFFU;
    std::uint32_t const c = (lock1 >> 16U) & 0xFFU;
    return ((a & b) | (a & c) | (b & c)) & 0x3U;
}

static_assert(lockSecure(0x00'00'00U) == 0 && lockSecure(0x01'01'01U) == 1
                && lockSecure(0x03'03'00U) == 3 && lockSecure(0x00'00'01U) == 0
                && lockSecure(0x01'00'01U) == 1,
              "LOCK_S by the majority of its three copies");

unsigned ok     = 0;
unsigned failed = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++failed;
    }
    UC_LOG_I("SBPI|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

void sbpiBurn() {
    auto const lock1 = Kvasir::Otp::readLockRowsByWindow(lockRow1);   // a lock row: the raw window
    auto const hardLock = lock1 ? lockSecure(*lock1) : 3U;
    auto const softLock = Kvasir::Otp::softLockSecure(page);
    bool const writable = hardLock == 0 && softLock == 0;
    auto const before   = Kvasir::Otp::readRaw(row);
    judge(lock1.has_value(), "readLockRowsByWindow(): PAGE60_LOCK1 read");
    judge(before.has_value(), "readRaw(): row 0xf00 readable for Secure code");
    UC_LOG_I("SBPI|ROW|{:#06x}|{:#08x}|LOCK_S {}|SW_LOCK60 SEC {}|{}",
             row,
             before.value_or(0U),
             hardLock,
             softLock,
             std::string_view{writable ? "writable" : "not writable"});
    if(!before) { return; }

    std::uint32_t const unset = ~*before & Kvasir::Otp::rowMask;
    if(unset == 0) {
        UC_LOG_I("SBPI|FULL|row {:#06x}: every bit set, nothing left to burn", row);
        return;
    }
    std::uint32_t const bit = unset & (~unset + 1U);   // the lowest bit not set yet
    std::uint32_t const word
      = *before | bit;   // a burn never clears a bit: what the row holds, and one more
    judge(std::popcount(word ^ *before) == 1 && (word & *before) == *before,
          "the word: the row as it is and one bit more");

    if constexpr(!burn) {
        UC_LOG_I("SBPI|DRY|{:#06x}|would burn {:#08x} (bit {}): nothing burnt, `burn` is false",
                 row,
                 word,
                 std::countr_zero(bit));
    } else {
        judge(writable, "page 60 writable for Secure code (LOCK_S and SW_LOCK60 SEC READ_WRITE)");
        if(!writable) { return; }
        judge(Kvasir::Otp::burnBySbpi(row, word, Kvasir::Otp::SbpiDpcr::rom),
              "burnBySbpi(): every instruction done, the PMC finished");
        auto const after = Kvasir::Otp::readRaw(row);
        judge(after.has_value() && *after == word,
              "read back through otp_access: the row is the word");
        UC_LOG_I("SBPI|BURNT|{:#06x}|{:#08x} (bit {})|reads {:#08x}",
                 row,
                 word,
                 std::countr_zero(bit),
                 after.value_or(0U));
    }
}
}   // namespace

int main() {
    HW::logBoardBanner();
    // the printer arms the block after a flash or reset: wait for it, so no line goes before it listens
    static_cast<void>(Kvasir::AnnouncedReset::waitForPrinter(3'000'000));
    UC_LOG_I("226_otp_sbpi_burn: {}",
             std::string_view{burn ? "BURNS one bit of row 0xf00" : "dry run, nothing burnt"});
    sbpiBurn();
    UC_LOG_I("SBPI|DONE|ok={}|failed={}", ok, failed);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
