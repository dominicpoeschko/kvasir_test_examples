// 85_register_semantics: what a register write does is decided by the field's write semantics,
// which come from the SVD itself - and the wrong spelling for a field is a build error, not a
// write the chip ignores. Every step reads the register back and checks it.
//
// What it shows
//   - Register::atomic(set(a), clear(b), write(field, value)) on an RP register: literal writes as
//     stores to the block's SET / CLR / XOR aliases (+0x2000 / +0x3000 / +0x1000; RP2040 data sheet
//     2.1.2, RP2350 2.1.3 "Atomic register access"; chip_rp_common/RegisterAlias.hpp). A write of
//     only 1s is one store to SET, of only 0s one store to CLR, a mix: one read and one store to
//     XOR - per register: the atomic writes of one register in one atomic() merge into one
//     access. No interrupt mask, safe against the other core and an ISR writing another field of
//     the same register. Here on GPIO15's pad register (PADS_BANK0), which nothing else uses
//   - toggle(field) on a plain read-write bit: read, flip, write back
//   - the field API at its cheapest (Register/Exec.hpp, Types.hpp Semantics::writeBackActs): a set() / clear() /
//     write() of a field is one load, one OR or BIC of the field's own bits, one store - the register's reserved
//     and read-only bits go back as read, only its one-to-* bits are written 0. Register::bit<N>(field): one bit of
//     a multi-bit field as a field of its own (here DRIVE's two bits). And all of it in a RAM function: apply() is
//     inlined to the end, check_ram_funcs fails the link of any variant (gcc -Og included) that would call into flash
//   - a write-one-to-clear flag (TIMER INTR.ALARM_3, `oneToClear` in the SVD), set by the hardware
//     when alarm 3 matches (its interrupt stays disabled), cleared with reset(flag): one store of
//     its bit, no read. clear() on it, which would write a 0 the hardware ignores, does not compile
//   - one literal write, three spellings: value<FT, V>(), std::integral_constant<FT, V>{} and the generated
//     FieldValue (FT the field's own type, here the enum DRIVEVal) are one action type - a store of the constant.
//     write() takes every integral constant of the field's type as a literal; a constant of another kind (an
//     interrupt index, a pin tag) is "type mismatch", never a runtime write
//   - (RP2350) POWMAN's password as a key field: the 36 protected registers carry PASSWORD[31:16],
//     write-only, and every partial write must name it - `set(BOD_CTRL::isolate)` alone does not
//     compile. A whole-register write without it compiles (every bit is supplied), and the chip
//     ignores it and sets BADPASSWD (RP2350 data sheet 6.4, "Writes to protected registers that
//     don't include the password are ignored, setting a flag in the BADPASSWD register") - which
//     this example provokes and clears again, with the password, as the flag needs
//
// What does not compile, each behind its own macro (compile main.cpp with -fsyntax-only -D<name>;
// the README has the full messages):
//   EXAMPLE85_CLEAR_W1C         clear() of a W1C flag: "use Register::reset to clear a flag"
//   EXAMPLE85_ATOMIC_W1C        atomic() of a W1C flag: "use reset() for a flag"
//   EXAMPLE85_VECTKEY           set(SCB::AIRCR::sysresetreq)
//   EXAMPLE85_POWMAN_NO_KEY     set(BOD_CTRL::isolate) (RP2350)
//   EXAMPLE85_BADPASSWD_NO_KEY  reset(BADPASSWD::badpasswd) (RP2350)
//       the last three: "... it has key bits the write does not supply (Register::Semantics)"
//   EXAMPLE85_FIELD_NOT_READ    result[field] of a field the apply() did not read: "... was not read in this apply()"
//   EXAMPLE85_TAG_AS_VALUE      write(Pad::drive, Kvasir::Nvic::Index<0>{}): an interrupt index is no value of
//                               the field's type, "type mismatch: the compile time value written to bits 5:4 ..."
//   EXAMPLE85_READ_WRITE_ONLY   readWhole(SIO::FIFO_WR::FULLREGISTER), a register no field of which can be read: its
//                               FULLREGISTER is write-only, "... is not marked as readable"
//
// Judged by the device itself: `REGS|DONE|ok=17|fail=0` (the RP2040, without POWMAN: ok=14).
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
using Kvasir::Register::atomic;

using Pad = Kvasir::Peripheral::PADS_BANK0::Registers<>::GPIO<15>::PAD;
using Timer
  = Kvasir::Peripheral::TIMER::Registers<0>;   // TIMER0 on the RP2350, TIMER on the RP2040
using Scb = Kvasir::Peripheral::SCB::Registers<>;
}   // namespace

// HW::TimerClock is listed for TIMER0 itself: out of reset and counting, so alarm 3 can match.
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::TimerClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
constexpr bool rp2040 = Kvasir::PinConfig::isRp2040(Kvasir::Chip::part);

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void check(bool             good,
           std::string_view what,
           std::uint32_t    got) {
    if(good) {
        ++ok;
        UC_LOG_I("REGS|OK|{}|{:#010x}", what, got);
    } else {
        ++fail;
        UC_LOG_E("REGS|FAIL|{}|{:#010x}", what, got);
    }
}

// a field's (or register's) value as a plain number
template<typename Field>
std::uint32_t valueOf(Field f) {
    return static_cast<std::uint32_t>(apply(read(f)));
}

std::uint32_t padWord() { return valueOf(Pad::FULLREGISTER); }

// bit positions of the pad register (RP2040 data sheet Table 346 / RP2350 Table 885: PDE 2,
// PUE 3, DRIVE 5:4, SCHMITT 1), from the generated fields themselves
constexpr std::uint32_t pueBit     = Pad::pue.mask;
constexpr std::uint32_t pdeBit     = Pad::pde.mask;
constexpr std::uint32_t schmittBit = Pad::schmitt.mask;
constexpr std::uint32_t driveMask  = Pad::drive.mask;
static_assert(pueBit == 1U << 3 && pdeBit == 1U << 2 && schmittBit == 1U << 1
              && driveMask == 3U << 4);

void pads() {
    auto const before = padWord();
    UC_LOG_I("GPIO15 pad before: {:#010x}", before);

    // A field write of all ones is one store to the SET alias, of all zeros one store to the CLR
    // alias - no read either time.
    apply(atomic(set(Pad::pue)));
    apply(atomic(clear(Pad::pde)));
    auto const pulled = padWord();
    check((pulled & pueBit) != 0 && (pulled & pdeBit) == 0
            && (pulled & ~(pueBit | pdeBit)) == (before & ~(pueBit | pdeBit)),
          "atomic(set(pue)), atomic(clear(pde)): one SET and one CLR store, nothing else changed",
          pulled);

    // The same for a two-bit field: 12 mA is 11 (SET), 2 mA is 00 (CLR).
    apply(atomic(write(Pad::DRIVEValC::_12ma)));
    auto const strong = padWord();
    apply(atomic(write(Pad::DRIVEValC::_2ma)));
    auto const weak = padWord();
    check((strong & driveMask) == driveMask && (weak & driveMask) == 0
            && (weak & ~driveMask) == (pulled & ~driveMask),
          "atomic(write(drive = 12 mA / 2 mA)): one SET store, one CLR store",
          weak);

    // 8 mA is 10: a bit to be 1 and one to be 0. The alias that does both is XOR, and what to flip
    // depends on the bits now - so this one reads the register, then stores (old ^ 10) & 11 to XOR
    // (pico-sdk's hw_write_masked). Still one store: an ISR that writes another field of the
    // register between the read and the store does not lose its write.
    apply(atomic(write(Pad::DRIVEValC::_8ma)));
    auto const mixed = padWord();
    check((mixed & driveMask) == (2U << 4) && (mixed & ~driveMask) == (weak & ~driveMask),
          "atomic(write(drive = 8 mA)): a read and one XOR store",
          mixed);

    // Two atomic writes to one register in one atomic() merge into one access: here a 1 and a 0,
    // so it is the XOR form too (one read, one store), not a SET and a CLR store.
    apply(atomic(clear(Pad::pue), set(Pad::pde), write(Pad::DRIVEValC::_4ma)));
    auto const back = padWord();
    check((back & (pueBit | pdeBit | driveMask)) == (pdeBit | (1U << 4))
            && (back & ~(pueBit | pdeBit | driveMask)) == (mixed & ~(pueBit | pdeBit | driveMask)),
          "atomic(clear(pue), set(pde), write(drive = 4 mA)): merged into one XOR store",
          back);

    // toggle() on a plain read-write bit: read, flip, write back (not atomic: the ISR-safe
    // spelling of a flip is atomic(write(...)) of the value you want).
    apply(toggle(Pad::schmitt));
    auto const flipped = padWord();
    check(((flipped ^ back) == schmittBit),
          "toggle(schmitt): exactly the one bit flipped",
          flipped);
    apply(toggle(Pad::schmitt));

    // Put the pad back as it was: a run-time value, written whole.
    apply(write(Pad::FULLREGISTER, before));
    check(padWord() == before, "the pad restored", padWord());
}

// Field writes from RAM: the RAM function's code calls nothing (check_ram_funcs at the link)
[[KVASIR_RAM_FUNC_ATTRIBUTES]] void padDriveFromRam(bool upper) {
    KVASIR_RAM_FUNC_MARK();
    using Kvasir::Register::bit;
    if(upper) {
        apply(set(bit<1>(Pad::drive)));
    } else {
        apply(set(bit<0>(Pad::drive)));
    }
    apply(Kvasir::Register::clear(Pad::schmitt));
}

void fieldApi() {
    using Kvasir::Register::bit;
    auto const before = padWord();
    static_assert(decltype(bit<0>(Pad::drive))::mask == 1U << 4
                    && decltype(bit<1>(Pad::drive))::mask == 1U << 5,
                  "bit<N>(DRIVE): the field's bits 4 and 5");

    apply(write(Pad::DRIVEValC::_2ma), set(Pad::schmitt));
    auto const two = padWord();
    padDriveFromRam(true);
    auto const eight = padWord();
    check((eight & driveMask) == (2U << 4) && (eight & schmittBit) == 0
            && (eight & ~(driveMask | schmittBit)) == (two & ~(driveMask | schmittBit)),
          "from RAM: set(bit<1>(DRIVE)) = 8 mA, clear(SCHMITT), the rest as it was",
          eight);
    padDriveFromRam(false);
    auto const twelve = padWord();
    check((twelve & driveMask) == driveMask, "from RAM: set(bit<0>(DRIVE)) = 12 mA", twelve);
    check(apply(read(bit<1>(Pad::drive))) == 1U && apply(read(bit<0>(Pad::drive))) == 1U,
          "read(bit<N>(DRIVE)): both bits 1",
          twelve);

    apply(write(Pad::FULLREGISTER, before));
    check(padWord() == before, "the pad restored after the field writes", padWord());
}

// One literal write, three spellings: value<FT, V>(), std::integral_constant<FT, V>{} and the generated FieldValue name
// one action type (Register/Factories.hpp), a store of the constant - an integral constant never takes the runtime
// write through its implicit conversion. FT is the field's own type, spelled through the field.
void integralConstants() {
    using Kvasir::Register::value;
    using FT = std::remove_cvref_t<decltype(Pad::drive)>::DataType;   // the enum DRIVEVal
    static_assert(
      std::is_same_v<decltype(write(Pad::drive, value<FT, FT::_8ma>())),
                     decltype(write(Pad::drive, std::integral_constant<FT, FT::_8ma>{}))>
        && std::is_same_v<decltype(write(Pad::drive, std::integral_constant<FT, FT::_8ma>{})),
                          decltype(write(Pad::DRIVEValC::_8ma))>,
      "value<FT, V>(), std::integral_constant<FT, V>{} and the FieldValue: one write");

    auto const before = padWord();
    apply(write(Pad::drive, std::integral_constant<FT, FT::_12ma>{}));
    auto const strong = padWord();
    check((strong & driveMask) == driveMask && (strong & ~driveMask) == (before & ~driveMask),
          "INTCONST: write(drive, std::integral_constant<DRIVEVal, _12ma>{}) = 12 mA",
          strong);
    apply(write(Pad::drive, value<FT, FT::_2ma>()));
    auto const weak = padWord();
    check((weak & driveMask) == 0 && (weak & ~driveMask) == (before & ~driveMask),
          "INTCONST: write(drive, value<DRIVEVal, _2ma>()) = 2 mA",
          weak);
    apply(write(Pad::FULLREGISTER, before));

#ifdef EXAMPLE85_TAG_AS_VALUE
    apply(write(Pad::drive, Kvasir::Nvic::Index<0>{}));
#endif
}

void timerFlag() {
    // Alarm 3 of the block HW::TimerClock counts with: its interrupt is not enabled (INTE), so the
    // match only sets the raw flag in INTR - a write-one-to-clear bit.
    apply(reset(Timer::INTR::alarm_3));   // a stale one, if any
    auto const now = valueOf(Timer::TIMERAWL::FULLREGISTER);
    apply(write(Timer::ALARM3::FULLREGISTER, now + 20U));   // 20 us from now; writing arms it

    Kvasir::Deadline<Clock> const deadline{5ms};
    while(valueOf(Timer::INTR::alarm_3) == 0) {
        if(deadline.expired()) {
            UC_LOG_W("alarm 3 did not match within 5 ms");
            break;
        }
    }
    auto const raised = valueOf(Timer::INTR::FULLREGISTER);
    check((raised & Timer::INTR::alarm_3.mask) != 0, "TIMER INTR.ALARM_3 set by the match", raised);

    // reset(): one store of the flag's bit. The other INTR bits are write-one-to-clear too, so the
    // store of 0s there changes nothing - which is why no read is needed (the generated INTR has
    // every bit in its write-ignored-if-zero mask).
    apply(reset(Timer::INTR::alarm_3));
    auto const cleared = valueOf(Timer::INTR::FULLREGISTER);
    check((cleared & Timer::INTR::alarm_3.mask) == 0, "reset(INTR.alarm_3) cleared it", cleared);

#ifdef EXAMPLE85_CLEAR_W1C
    apply(clear(Timer::INTR::alarm_3));
#endif
#ifdef EXAMPLE85_ATOMIC_W1C
    apply(atomic(set(Timer::INTR::alarm_3)));
#endif
#ifdef EXAMPLE85_VECTKEY
    apply(set(Scb::AIRCR::sysresetreq));
#endif
#ifdef EXAMPLE85_FIELD_NOT_READ
    auto const padRead = apply(read(Pad::pue));
    (void)padRead[Pad::pde];
#endif
#ifdef EXAMPLE85_READ_WRITE_ONLY
    (void)Kvasir::Register::readWhole(Kvasir::Peripheral::SIO::Registers<0>::FIFO_WR::FULLREGISTER);
#endif
}

#ifndef KVASIR_CHIP_RP2040
using Powman = Kvasir::Peripheral::POWMAN::Registers<>;

void powmanPassword() {
    apply(write(Powman::BADPASSWD::PASSWORDValC::password), reset(Powman::BADPASSWD::badpasswd));
    auto const isolateBefore = valueOf(Powman::BOD_CTRL::isolate);

    // A whole-register write supplies every bit, the key included, so it compiles - with 0 in the
    // key, the chip ignores it and raises BADPASSWD. ISOLATE is written as it already is: even a
    // write that got through would change nothing.
    apply(write(Powman::BOD_CTRL::FULLREGISTER,
                Kvasir::Register::deposit(Powman::BOD_CTRL::isolate, isolateBefore)));
    auto const flagged = valueOf(Powman::BADPASSWD::FULLREGISTER);
    check((flagged & Powman::BADPASSWD::badpasswd.mask) != 0,
          "POWMAN BOD_CTRL written without the password: BADPASSWD set",
          flagged);

    // The flag is write-one-to-clear AND in a protected register: reset() alone would be a partial
    // write without the key (a build error); merged with the password, it is one store of
    // 0x5AFE0001.
    apply(write(Powman::BADPASSWD::PASSWORDValC::password), reset(Powman::BADPASSWD::badpasswd));
    auto const clearedFlag = valueOf(Powman::BADPASSWD::FULLREGISTER);
    check((clearedFlag & Powman::BADPASSWD::badpasswd.mask) == 0,
          "BADPASSWD cleared with the password",
          clearedFlag);

    // The partial write the key makes the compiler insist on: the same value, with the password.
    if(isolateBefore == 0) {
        apply(write(Powman::BOD_CTRL::PASSWORDValC::password), clear(Powman::BOD_CTRL::isolate));
    }
    auto const after = valueOf(Powman::BADPASSWD::FULLREGISTER);
    check((after & Powman::BADPASSWD::badpasswd.mask) == 0,
          "BOD_CTRL written with the password: no BADPASSWD",
          after);

    #ifdef EXAMPLE85_POWMAN_NO_KEY
    apply(set(Powman::BOD_CTRL::isolate));
    #endif
    #ifdef EXAMPLE85_BADPASSWD_NO_KEY
    apply(reset(Powman::BADPASSWD::badpasswd));
    #endif
}
#endif
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "85_register_semantics: atomic aliases on GPIO15's pad, a write-one-to-clear TIMER "
      "flag{}",
      std::string_view{rp2040 ? "" : ", POWMAN's password"});

    pads();
    fieldApi();
    integralConstants();
    timerFlag();
#ifndef KVASIR_CHIP_RP2040
    powmanPassword();
#endif

    UC_LOG_I("REGS|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
