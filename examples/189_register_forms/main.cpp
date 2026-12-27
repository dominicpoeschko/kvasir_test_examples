// 189_register_forms: four pieces of the register layer next to what they replace. No wiring. Every second one round of
// checks, one `REGFORMS|CHECK` line each, then `REGFORMS|DONE|ok=..|fail=..` (counts since boot).
//
// What it shows
//   - Kvasir::Memory::storeBytes, loadBytesAligned / storeBytesAligned, fillBytes: the writing forms and the copy for
//     device memory that takes aligned word accesses (a USB controller's buffer RAM), checked on a RAM buffer
//   - Kvasir::Memory::loadBytes(address, bytes, n): a byte copy from an address that is memory, not a register (the
//     image's own vector table) - one std::memcpy, the cast inside the register layer - and the same 16 words through
//     Memory::loadWords (word loads in address order): equal, word 0 a RAM address (the initial stack pointer), word 1
//     odd (a Thumb reset entry)
//   - Register::fieldAt<Bit>(R{}): the generated field of RESETS.RESET_DONE that holds the bit PIO0's reset lives in,
//     with its name from the register's own field list - the field itself, not a hand mask: it reads 1, PIO0 is out of
//     reset (it runs below)
//   - Register::bit<N, bool>(field): one bit of a multi-bit field as a field of its own with a bool value - PIO0 SM1's
//     bit of CTRL.SM_ENABLE read as a bool
//   - Register::atomic(set(trigger)): PIO0 SM0's bit of CTRL.SM_RESTART (a self-clearing one-to-set trigger) as ONE
//     store to CTRL's SET alias, pico-sdk's hw_set_bits. SM0 sits on a `wait 1 irq 7` written to its SM0_INSTR
//     (EXEC_STALLED reads 1); the restart clears "any stalled instruction written to SMx_INSTR" (RP2040 datasheet CTRL,
//     md l.21036; RP2350 md l.49690 - the program counter is NOT reset, so the PC proves nothing), so EXEC_STALLED
//     reads 0 after it, and SM1, running beside it, is still enabled: the store touched no SM_ENABLE bit
//   - that the store is the alias ONLY, against a bus master writing CTRL at the same time: a DMA channel (paced by
//     DMA timer 0, one write every 7 cycles) toggles SM2's SM_ENABLE bit through CTRL's XOR alias (+0x1000) 512 times
//     (an even number: SM2 ends as it started) while the CPU restarts SM0 in a loop. A read-modify-write of CTRL
//     writes SM2's bit back as it read it, so a toggle that lands between its read and its write is lost and SM2 can
//     end flipped; the alias store cannot lose one. 64 runs at different start phases: atomic(set(trigger)) keeps
//     SM2 in every run, and the plain set(trigger) - the masked RMW - as the control loses a toggle in some (the race
//     is real, the check could see it)
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <bit>
#include <chip/rp_common/DMA.hpp>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/RegisterAlias.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Port/LinkerSymbols.hpp>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/BusAddress.hpp>
#include <peripherals/RESETS.hpp>
#include <span>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// One instruction looping on itself (SM0) / two (SM1): both machines run, neither touches a pin or a FIFO.
struct Spin : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    a.label("top");
    a.jmp("top");
})> {};

struct Spin2 : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    a.label("top");
    a.nop();
    a.jmp("top");
})> {};

namespace HW {
struct Sm0Config {
    static constexpr auto   clockSpeed  = HW::clockSpeedValue;
    static constexpr auto   pioInstance = 0;
    static constexpr auto   smInstance  = 0;
    static constexpr double clockDiv    = 1.0;
};

struct Sm1Config {
    static constexpr auto   clockSpeed    = HW::clockSpeedValue;
    static constexpr auto   pioInstance   = 0;
    static constexpr auto   smInstance    = 1;
    static constexpr auto   programOffset = 4;   // after Spin's slot
    static constexpr double clockDiv      = 1.0;
};
}   // namespace HW

namespace HW {
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeOutput(Pin::led{}));
};
}   // namespace HW

// one channel: the toggler of the alias check (no interrupt, no callback)
struct DmaConfig {
    static constexpr auto numberOfChannels = 1;
    static constexpr auto isrPriority      = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

using Sm0 = Kvasir::Pio::StateMachine<Spin, HW::Sm0Config>;
using Sm1 = Kvasir::Pio::StateMachine<Spin2, HW::Sm1Config>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         Sm0,
                                         Sm1,
                                         Dma>;

namespace {
namespace Reg = Kvasir::Register;

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("REGFORMS|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("REGFORMS|CHECK|{}|FAIL", what);
    }
}

void memoryBytes() {
    constexpr std::size_t words = 16;
    auto const            table = Kvasir::Startup::linkerAddress<_LINKER_vectors_start_>();

    std::array<std::uint32_t, words> viaBytes{};
    Kvasir::Memory::loadBytes(table,
                              std::as_writable_bytes(std::span{viaBytes}).data(),
                              sizeof(viaBytes));
    std::array<std::uint32_t, words> viaWords{};
    Kvasir::Memory::loadWords(table, viaWords.data(), words);

    UC_LOG_I("REGFORMS|vector table at {:#010x}: sp {:#010x}, reset {:#010x}",
             table,
             viaBytes[0],
             viaBytes[1]);
    judge(viaBytes == viaWords, "loadBytes and loadWords read the same 16 words");

    // The writing forms and the aligned copy, on RAM of this function: storeBytes (one memcpy), storeBytesAligned /
    // loadBytesAligned (words where both ends are word aligned, bytes otherwise - what a controller's buffer RAM
    // takes), fillBytes (one memset).
    alignas(4) std::array<std::byte, sizeof(viaWords)> ram{};
    auto const                                         ramAt = Kvasir::busAddress(ram.data());
    Kvasir::Memory::storeBytes(ramAt, std::as_bytes(std::span{viaWords}).data(), ram.size());
    std::array<std::uint32_t, words> back{};
    Kvasir::Memory::loadBytesAligned(ramAt + 1,   // off a word: bytes, then words, then bytes
                                     std::as_writable_bytes(std::span{back}).data(),
                                     ram.size() - 1);
    bool shifted = true;
    for(std::size_t i = 0; i + 1 != ram.size(); ++i) {
        shifted = shifted && std::as_bytes(std::span{back})[i] == ram[i + 1];
    }
    Kvasir::Memory::storeBytesAligned(ramAt,
                                      std::as_bytes(std::span{viaWords}).data() + 4,
                                      ram.size() - 4);
    bool const moved = std::as_bytes(std::span{viaWords})[4] == ram[0]
                    && ram[ram.size() - 5] == std::as_bytes(std::span{viaWords})[ram.size() - 1];
    Kvasir::Memory::fillBytes(ramAt, std::byte{0xA5}, ram.size());
    bool filled = true;
    for(auto const b : ram) { filled = filled && b == std::byte{0xA5}; }
    judge(shifted && moved && filled,
          "storeBytes, loadBytesAligned, storeBytesAligned and fillBytes on a RAM buffer");
    judge(viaBytes[0] >= Kvasir::Startup::linkerAddress<_LINKER_ram_start_>()
            && viaBytes[0] <= Kvasir::Startup::linkerAddress<_LINKER_ram_end_>(),
          "word 0 is a RAM address (the initial stack pointer)");
    judge((viaBytes[1] & 1U) != 0, "word 1 is a Thumb address (the reset entry)");
}

using ResetDone = Kvasir::Peripheral::RESETS::Registers<>::RESET_DONE;

// the generated name of the field that holds Bit: R's field_names are in the order of its fields
template<typename R,
         unsigned Bit>
consteval std::string_view nameOfFieldAt() {
    constexpr auto mask = Reg::FieldAt<R, Bit>::mask;
    for(std::size_t i = 0; i < R::field_names.size(); ++i) {
        if(Reg::fieldMasks<R>[i] == mask) { return R::field_names[i]; }
    }
    return "?";
}

void fieldAtBit() {
    constexpr unsigned pioBit = static_cast<unsigned>(std::countr_zero(ResetDone::pio0.mask));
    static_assert(std::is_same_v<Reg::FieldAt<ResetDone, pioBit>,
                                 std::remove_cvref_t<decltype(ResetDone::pio0)>>,
                  "fieldAt<bit> is the generated field");
    constexpr std::string_view name = nameOfFieldAt<ResetDone, pioBit>();
    auto const                 done = get<0>(apply(read(Reg::fieldAt<pioBit>(ResetDone{}))));
    UC_LOG_I("REGFORMS|RESET_DONE bit {} is field {}: {}", pioBit, name, done);
    judge(name == "pio0" && done == 1, "fieldAt<bit>(RESET_DONE): the pio0 field, out of reset");
}

constexpr std::uint16_t waitIrq7 = Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
                                       a.wait(1, Kvasir::Pio::Wait::irq, 7);   // never raised here
                                   }).words[0];

void atomicRestart() {
    using Ctrl = Kvasir::Peripheral::PIO::Registers<0>::CTRL;
    Sm0::exec(waitIrq7);   // stalls: IRQ flag 7 is never set
    bool const stalled = Sm0::execStalled();
    judge(stalled, "SM0 stalled on an executed `wait 1 irq 7`");

    apply(Reg::atomic(Reg::set(Sm0::smRestart)));   // one store to CTRL's SET alias (+0x2000)

    bool const released = !Sm0::execStalled();
    bool const sm1On    = get<0>(apply(read(Reg::bit<1, bool>(Ctrl::sm_enable))));
    bool const sm0On    = get<0>(apply(read(Reg::bit<0, bool>(Ctrl::sm_enable))));
    UC_LOG_I(
      "REGFORMS|after atomic(set(SM0 SM_RESTART)): SM0 stalled {}, SM0 enabled {}, SM1 enabled {}",
      !released,
      sm0On,
      sm1On);
    judge(released, "SM_RESTART through the SET alias cleared the stalled instruction");
    judge(sm0On && sm1On, "SM0 and SM1 still enabled: the alias store touched no SM_ENABLE bit");
}

// The alias against a concurrent writer. SM2 is in no Startup entry: with its reset configuration it runs whatever is
// at its PC 0 - Spin's `jmp top` - when enabled, and touches no pin or FIFO.
using Ctrl                        = Kvasir::Peripheral::PIO::Registers<0>::CTRL;
constexpr auto          sm2Enable = Reg::bit<2, bool>(Ctrl::sm_enable);
constexpr auto          togglerCh = Dma::Channel::ch0;
constexpr std::uint32_t toggles   = 512;   // even: SM2 ends as it started
constexpr unsigned      phases    = 64;
constexpr std::uint32_t ctrlXorAlias
  = Reg::RegisterTraits<Ctrl::Addr>::address + Kvasir::Rp::aliasXor;
// DMA pacing timer 0 at X/Y = 1/7 of clk_sys: one toggle every 7 cycles. Unpaced (a write nearly every cycle) the
// toggles a read-modify-write loses come in pairs as often as not - the same count in every window - and SM2's state
// after an even number of toggles cannot show them; a period prime to the loop's spreads the phases.
using DmaTimer0                     = Kvasir::Peripheral::DMA::Registers<>::TIMER0;
constexpr std::uint32_t paceDivisor = 7;
// one word, read again for every transfer, written to the same address
constexpr Kvasir::DMA::ChannelConfig toggleConfig{.priority       = Dma::Priority::low,
                                                  .trigger        = Dma::TriggerSource::timer0,
                                                  .size           = Dma::TransferSize::size32,
                                                  .incrementRead  = false,
                                                  .incrementWrite = false};
// in RAM (not .rodata in flash): the DMA's source word
constinit std::uint32_t sm2Bit = Reg::deposit(Ctrl::sm_enable, 1U << 2U);

struct RaceRun {
    bool          kept;       // SM2's enable as before the toggles
    std::uint32_t restarts;   // SM0 restarts while the DMA ran
};

template<bool Alias>
RaceRun race(unsigned phase) {
    bool const before = get<0>(apply(read(sm2Enable)));
    Dma::start<togglerCh, toggleConfig>(ctrlXorAlias,
                                        std::bit_cast<std::uint32_t>(&sm2Bit),
                                        toggles);
    for(unsigned volatile d = 0; d < phase; d = d + 1) {}   // a different start phase per run
    std::uint32_t restarts = 0;
    // BUSY, not ready(): a bus error ends the transfer too, and such a channel is never ready
    while(Dma::channelState<togglerCh>().busy) {
        if constexpr(Alias) {
            apply(Reg::atomic(Reg::set(Sm0::smRestart)));   // one store to CTRL + 0x2000
        } else {
            // read CTRL, OR the bit, store CTRL: SM_ENABLE written back as read
            apply(Reg::set(Sm0::smRestart));
        }
        ++restarts;
    }
    if(Dma::busError<togglerCh>()) {
        static_cast<void>(Dma::abort<togglerCh>());   // the next run starts again
    }
    bool const after = get<0>(apply(read(sm2Enable)));
    return {after == before, restarts};
}

template<bool Alias>
void raceSweep(unsigned&      kept,
               std::uint32_t& restarts) {
    kept     = 0;
    restarts = 0;
    for(unsigned phase = 0; phase != phases; ++phase) {
        auto const r = race<Alias>(phase * 3U);
        kept += r.kept ? 1U : 0U;
        restarts += r.restarts;
    }
    apply(Reg::atomic(Reg::clear(sm2Enable)));   // SM2 off again, whatever the run left
}

void aliasAgainstDma() {
    apply(write(DmaTimer0::x, Reg::value<std::uint32_t, 1U>()),
          write(DmaTimer0::y, Reg::value<std::uint32_t, paceDivisor>()));
    unsigned      aliasKept     = 0;
    std::uint32_t aliasRestarts = 0;
    raceSweep<true>(aliasKept, aliasRestarts);
    unsigned      rmwKept     = 0;
    std::uint32_t rmwRestarts = 0;
    raceSweep<false>(rmwKept, rmwRestarts);
    UC_LOG_I(
      "REGFORMS|DMA toggling SM2 via CTRL XOR alias every {} cycles, {} runs of {}: "
      "atomic(set) kept SM2 {}/{} ({} restarts), plain set (RMW) kept {}/{} ({} restarts)",
      paceDivisor,
      phases,
      toggles,
      aliasKept,
      phases,
      aliasRestarts,
      rmwKept,
      phases,
      rmwRestarts);
    judge(aliasKept == phases && aliasRestarts > phases,
          "atomic(set(SM_RESTART)) under DMA toggles of SM2: no toggle lost in any run (alias "
          "store only)");
    judge(
      rmwKept < phases,
      "control, plain set(SM_RESTART) (RMW) under the same toggles: lost some (the race is real)");
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "189_register_forms: Memory::loadBytes, fieldAt, bit<N, bool>, atomic(set(trigger)) on PIO0 "
      "SM0/SM1, against a DMA writing CTRL");

    HW::Every<Clock> tick{1s};
    while(true) {
        if(tick.due()) {
            apply(toggle(HW::Pin::led{}));
            memoryBytes();
            fieldAtBit();
            atomicRestart();
            aliasAgainstDma();
            UC_LOG_I("REGFORMS|DONE|ok={}|fail={}", ok, fail);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
