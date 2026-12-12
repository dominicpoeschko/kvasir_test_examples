// 150_register_traits: Kvasir::Register::RegisterTraits - a register's facts and its whole-word access under a public
// name - Register::Mmio, the register layer's one raw access, and Kvasir::Memory on it for memory that is not a
// register (the boot ROM here). Judges itself: RTRAITS|DONE|ok=..|fail=..
//
// What it shows
//   - RegisterTraits<R> for R = the register's Addr, one of its FieldLocations, or an Action on it: the same
//     address, RegType and masks (static_asserts), logged for RESETS.RESET_DONE
//   - a register picked at run time: a fold over the candidate register types, RegisterTraits<Reg::Addr>::read() on
//     the match - one word load, no cast, judged against readWhole() of the same register
//   - Register::Mmio<T>::load(address) is what RegisterTraits::read() does: the same word
//   - Register::Identity / identityOfAccess / masksMatchFields: the generated write-ignored masks of RESETS.RESET and
//     RESET_DONE follow from their fields (static_asserts on Register::fieldMasks)
//   - Kvasir::Memory::load<T> / loadWords: the boot ROM's magic at 0x10 - 'M', 'u', 0x01 on the RP2040 (RP2040
//     datasheet 2.8.3 Table 164), 'M', 'u', 0x02 on the RP2350 (RP2350 datasheet 5.4.1 Table 464); the version byte
//     at 0x13 is logged, not judged; three word loads from 0x10 judged against the byte and halfword loads
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/Register/Mmio.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <peripherals/RESETS.hpp>
#include <string_view>
#include <type_traits>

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
namespace Reg = Kvasir::Register;
using Resets  = Kvasir::Peripheral::RESETS::Registers<>;

// the same facts from the Addr, a field of the register and an action on it
using DoneTraits = Reg::RegisterTraits<Resets::RESET_DONE::Addr>;
using DoneFieldTraits
  = Reg::RegisterTraits<std::remove_cvref_t<decltype(Resets::RESET_DONE::FULLREGISTER)>>;
using DoneReadTraits = Reg::RegisterTraits<decltype(read(Resets::RESET_DONE::FULLREGISTER))>;
static_assert(DoneTraits::address == DoneFieldTraits::address
              && DoneTraits::address == DoneReadTraits::address);
static_assert(std::is_same_v<DoneTraits::RegType,
                             std::uint32_t>
              && std::is_same_v<DoneFieldTraits::RegType,
                                DoneReadTraits::RegType>);
static_assert(DoneTraits::writeIgnoredIfZeroMask == DoneFieldTraits::writeIgnoredIfZeroMask);
static_assert(
  Reg::RegisterTraits<Resets::RESET::Addr>::address + 8 == DoneTraits::address,
  "RESET_DONE is RESET + 8 (RP2040 datasheet 2.14.3 Table 202, RP2350 datasheet 7.5.3 Table 566)");

// every field of RESET is plain read-write (a 0 is a value), every field of RESET_DONE read-only (a write does
// nothing): the generated write-ignored masks must be what the fields say
template<typename R,
         Reg::Identity Id>
constexpr bool masksFollowFields() {
    std::array<Reg::Identity, Reg::fieldMasks<R>.size()> ids{};
    for(auto& id : ids) { id = Id; }
    return Reg::masksMatchFields<typename R::Addr>(Reg::fieldMasks<R>, ids);
}

static_assert(Reg::identityOfAccess<Reg::ReadOnlyAccess> == Reg::Identity::zero);
static_assert(Reg::identityOfAccess<Reg::ReadWriteAccess> == Reg::Identity::none);
static_assert(masksFollowFields<Resets::RESET,
                                Reg::Identity::none>());
static_assert(masksFollowFields<Resets::RESET_DONE,
                                Reg::Identity::zero>());

// a register chosen by an index known only at run time: one load of the match
template<typename... Regs>
std::uint32_t readPicked(unsigned which) {
    std::uint32_t word = 0;
    unsigned      i    = 0;
    (void)((i++ == which && (word = Reg::RegisterTraits<typename Regs::Addr>::read(), true))
           || ...);
    return word;
}

// the boot ROM's fixed locations (RP2040 datasheet 2.8.3 Table 164, RP2350 datasheet 5.4.1 Table 464)
constexpr std::uintptr_t romMagic    = 0x10;
constexpr std::uintptr_t romVersion  = 0x13;
constexpr std::uintptr_t romFirstPtr = 0x14;
#ifdef KVASIR_CHIP_RP2040
constexpr std::uint8_t romMagicThird = 0x01;
#else
constexpr std::uint8_t romMagicThird = 0x02;
#endif

std::uint32_t ok{};
std::uint32_t fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("RTRAITS|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    UC_LOG_I(
      "RTRAITS|RESET_DONE|address={:#010x}|bytes={}|writeIgnoredIfZero={:#010x}|writeIgnoredIfOne={"
      ":#010x}",
      DoneTraits::address,
      static_cast<std::uint32_t>(sizeof(DoneTraits::RegType)),
      DoneTraits::writeIgnoredIfZeroMask,
      DoneTraits::writeIgnoredIfOneMask);

    // RESET and RESET_DONE do not change while main runs (no block is put into or out of reset here)
    auto const reset = readWhole(Resets::RESET::FULLREGISTER);
    auto const done  = readWhole(Resets::RESET_DONE::FULLREGISTER);
    UC_LOG_I("RTRAITS|RESETS|RESET={:#010x}|RESET_DONE={:#010x}", reset, done);

    for(unsigned i = 0; i != 2; ++i) {
        unsigned which = i;
        asm volatile(
          ""
          : "+r"(which));   // the index is a run-time value: no constant folding of the pick
        auto const picked = readPicked<Resets::RESET, Resets::RESET_DONE>(which);
        UC_LOG_I("RTRAITS|PICKED|which={}|word={:#010x}", which, picked);
        judge(picked == (i == 0 ? reset : done),
              i == 0 ? "picked RESET at run time is readWhole(RESET)"
                     : "picked RESET_DONE at run time is readWhole(RESET_DONE)");
    }

    judge(Reg::Mmio<std::uint32_t>::load(DoneTraits::address) == DoneTraits::read(),
          "Mmio::load(address) is RegisterTraits::read()");
    judge(DoneTraits::read() == done, "RegisterTraits::read() is readWhole(FULLREGISTER)");

    // the boot ROM through Kvasir::Memory: byte loads, a halfword load, three word loads
    auto const m0      = Kvasir::Memory::load<std::uint8_t>(romMagic);
    auto const m1      = Kvasir::Memory::load<std::uint8_t>(romMagic + 1);
    auto const m2      = Kvasir::Memory::load<std::uint8_t>(romMagic + 2);
    auto const version = Kvasir::Memory::load<std::uint8_t>(romVersion);
    auto const ptr0    = Kvasir::Memory::load<std::uint16_t>(romFirstPtr);
    UC_LOG_I("RTRAITS|ROM|magic={:#04x} {:#04x} {:#04x}|version={}|first pointer={:#06x}",
             m0,
             m1,
             m2,
             version,
             ptr0);
    judge(m0 == 'M' && m1 == 'u' && m2 == romMagicThird,
          "Memory::load: the boot ROM magic is 'M', 'u', the chip's byte");

    std::array<std::uint32_t, 3> words{};
    Kvasir::Memory::loadWords(romMagic, words.data(), words.size());
    UC_LOG_I("RTRAITS|ROM|words={:#010x} {:#010x} {:#010x}", words[0], words[1], words[2]);
    std::uint32_t const fromBytes = std::uint32_t{m0} | (std::uint32_t{m1} << 8U)
                                  | (std::uint32_t{m2} << 16U) | (std::uint32_t{version} << 24U);
    judge(words[0] == fromBytes && (words[1] & 0xFFFFU) == ptr0,
          "Memory::loadWords: the words hold the byte and halfword loads (little-endian)");

    UC_LOG_I("RTRAITS|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
