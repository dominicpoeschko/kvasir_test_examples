// 246_dma_flash_pause: a DMA copy out of the flash goes on over an erase. While XIP is off the flash answers nobody; the
// package pauses the channels that read it and lets the others run. Two unpaced copies read a known table through the
// uncached window while flash commands come at every point of them; a third channel notes the time in SRAM meanwhile.
// Judges itself: one line per check, then DMAPAUSE|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Flash::XipDisabler (chip/rp_common/XipControl.hpp, DmaFlashPause.hpp): every erase, program and direct
//     command pauses the channels with an address in the flash, and those that chain to one; nothing to call
//   - a channel that names no flash address is not paused: the time stamps go on through the erase
//   - Kvasir::Flash::opTimes(): how long the erase was
//   - Kvasir::Qmi::jedecId() (RP2350): a flash command that wears nothing, thousands of times
//   - EXAMPLES_DMA_FLASH_UNPAUSED (CMake, off; RP2350): XIP off and on past the pause, to see what it is for
#include "Board.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chip/rp_common/DMA.hpp>
#include <chip/rp_common/FlashRegion.hpp>
#ifdef KVASIR_CHIP_RP2350
    #include <chip/rp_common/Qmi.hpp>
#endif
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::TimerClock;

struct DmaConfig {
    static constexpr auto numberOfChannels     = 3;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma>;

namespace {
// A quarter into the flash: behind the image, clear of what the other examples keep at the end of it.
using Region = Kvasir::Flash::Region<HW::Board::flashBytes / 4, 1>;

using C = Dma::Channel;

constexpr std::size_t words = 256;

constexpr std::uint32_t tableWord(std::size_t i) {
    return static_cast<std::uint32_t>(i) * 0x0101'0301U + 0x5A00'00A5U;
}

// in flash (.rodata); no word is 0 or all ones, and none is there twice
constexpr auto table = [] {
    std::array<std::uint32_t, words> t{};
    for(std::size_t i = 0; i != t.size(); ++i) { t[i] = tableWord(i); }
    return t;
}();

#ifdef KVASIR_CHIP_RP2350
constexpr Kvasir::DMA::ChannelConfig copy{.priority       = Dma::Priority::low,
                                          .trigger        = Dma::TriggerSource::permanent,
                                          .size           = Dma::TransferSize::size32,
                                          .incrementRead  = true,
                                          .incrementWrite = true};
#endif

// a copy at a word every 20 us: longer than what Flash::Region does in front of an erase (it counts clk_sys, 0.25 ms)
constexpr Kvasir::DMA::ChannelConfig pacedCopy{.priority       = Dma::Priority::low,
                                               .trigger        = Dma::TriggerSource::timer0,
                                               .size           = Dma::TransferSize::size32,
                                               .incrementRead  = true,
                                               .incrementWrite = true};

// the time every 20 us, taken by the DMA
constexpr Kvasir::DMA::ChannelConfig stampEvery{.priority       = Dma::Priority::high,
                                                .trigger        = Dma::TriggerSource::timer0,
                                                .size           = Dma::TransferSize::size32,
                                                .incrementRead  = false,
                                                .incrementWrite = true};
constexpr std::uint32_t              paceHz = 50'000;

std::array<std::uint32_t, words> first{};
std::array<std::uint32_t, words> second{};
std::array<std::uint32_t, 5000>  stamps{};   // 100 ms
std::atomic<unsigned>            ended{};

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    ++(good ? ok : fail);
    UC_LOG_I("DMAPAUSE|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

struct Count {
    std::uint32_t   rounds{};
    std::uint32_t   inFlight{};    // rounds in which a copy still ran after the command
    std::uint32_t   busErrors{};   // copies the DMA gave up
    std::uint32_t   wrongWords{};
    std::uint32_t   late{};       // rounds with a copy that did not end
    Clock::duration commands{};   // the time of the commands, all rounds
};

template<Kvasir::DMA::ChannelConfig Cfg>
void startCopies() {
    first.fill(0);
    second.fill(0);
    ended.store(0, std::memory_order_relaxed);
    auto const from = Kvasir::Flash::uncached(Kvasir::busAddress(table.data()));
    Dma::start<C::ch0, Cfg>(Kvasir::busAddress(first.data()), from, words, [] {
        ended.fetch_add(1, std::memory_order_release);
    });
    Dma::start<C::ch1, Cfg>(Kvasir::busAddress(second.data()), from, words, [] {
        ended.fetch_add(1, std::memory_order_release);
    });
}

/// `command` in the middle of the two copies, `wait` after their start.
template<Kvasir::DMA::ChannelConfig Cfg,
         typename F>
void round(Count&          c,
           Clock::duration wait,
           F               command) {
    startCopies<Cfg>();
    auto const start = Clock::now();
    while(Clock::now() - start < wait) {}
    ++c.rounds;
    auto const before = Clock::now();
    command();
    c.commands += Clock::now() - before;
    if(ended.load(std::memory_order_acquire) != 2) { ++c.inFlight; }
    auto const end = Clock::now() + 20ms;
    while(ended.load(std::memory_order_acquire) != 2 && Clock::now() < end) {}
    if(ended.load(std::memory_order_acquire) != 2) { ++c.late; }
    c.busErrors += (Dma::busError<C::ch0>() ? 1U : 0U) + (Dma::busError<C::ch1>() ? 1U : 0U);
    for(std::size_t i = 0; i != words; ++i) {
        c.wrongWords
          += (first[i] != tableWord(i) ? 1U : 0U) + (second[i] != tableWord(i) ? 1U : 0U);
    }
    static_cast<void>(Dma::abort<C::ch0, C::ch1>());
}

void report(std::string_view what,
            Count const&     c) {
    UC_LOG_I(
      "DMAPAUSE|{}|{} rounds, {} into a running copy|{} bus errors, {} wrong words, {} "
      "late|command {}",
      what,
      c.rounds,
      c.inFlight,
      c.busErrors,
      c.wrongWords,
      c.late,
      std::chrono::duration_cast<std::chrono::nanoseconds>(c.commands) / c.rounds);
    judge(c.inFlight * 4 > c.rounds && c.busErrors == 0 && c.wrongWords == 0 && c.late == 0, what);
}

/// How long the two copies take alone.
template<Kvasir::DMA::ChannelConfig Cfg>
Clock::duration copyTime() {
    startCopies<Cfg>();
    auto const start = Clock::now();
    while(ended.load(std::memory_order_acquire) != 2 && Clock::now() - start < 100ms) {}
    return Clock::now() - start;
}

#ifdef KVASIR_CHIP_RP2350
constexpr std::uint32_t commandRounds = 20'000;

// The same command with no channel running: what a flash operation pays for the look at the channels.
void idleCommand() {
    auto const start = Clock::now();
    for(std::uint32_t i = 0; i != 1000; ++i) { static_cast<void>(Kvasir::Qmi::jedecId()); }
    auto const took
      = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start) / 1000;
    UC_LOG_I("DMAPAUSE|a command, no channel running|{}", took);
    judge(took < 1ms, "a command takes less than 1 ms");
}

    #ifdef EXAMPLES_DMA_FLASH_UNPAUSED
// XIP off without XipDisabler::disable(), which pauses the channels: never like this in a program
[[KVASIR_RAM_FUNC_ATTRIBUTES]] void xipOffUnpaused(Kvasir::Flash::XipDisabler& xip) {
    KVASIR_RAM_FUNC_MARK();
    xip.connectInternalFlash();
    xip.flashExitXip();
    xip.enable();
}

void unpaused() {
    auto const length = copyTime<copy>();
    Count      c{};
    for(std::uint32_t i = 0; i != 1000; ++i) {
        round<copy>(c, length * i / 1000, [] {
            Kvasir::Flash::XipDisabler   xip{};
            Kvasir::Core::IrqGuard const guard{};
            xipOffUnpaused(xip);
        });
    }
    UC_LOG_I("DMAPAUSE|XIP off and on past the pause|{} rounds|{} bus errors, {} wrong words",
             c.rounds,
             c.busErrors,
             c.wrongWords);
    judge(c.busErrors != 0 && c.wrongWords != 0, "without the pause the copies are wrong");
}
    #endif

void commands(std::string_view what) {
    auto const length = copyTime<copy>();
    auto const id     = Kvasir::Qmi::jedecId();
    bool       same   = true;
    Count      c{};
    UC_LOG_I("DMAPAUSE|both copies alone|{}",
             std::chrono::duration_cast<std::chrono::microseconds>(length));
    for(std::uint32_t i = 0; i != commandRounds; ++i) {
        // every point of the copies, not in order
        round<copy>(c, length * ((i * 389U) % 1000U) / 1000, [&] {
            auto const now = Kvasir::Qmi::jedecId();
            same = same && now.manufacturer == id.manufacturer && now.capacity == id.capacity;
        });
    }
    report(what, c);
    judge(same, "every command had its answer");
}

// The flash at a slow SCK: the reads that are on their way when a channel is paused take the longest then. CLKDIV "can
// be changed on-the-fly" (RP2350 datasheet Table 1406); 12 is the boot ROM's.
void slowFlash() {
    using Timing       = Kvasir::Peripheral::QMI::Registers<0>::M0_TIMING;
    auto const divider = get<0>(apply(read(Timing::clkdiv)));
    apply(write(Timing::clkdiv, Kvasir::Register::value<std::uint32_t, 12>()));
    commands("commands, the flash at the boot ROM's divider");
    apply(write(Timing::clkdiv, divider));
}
#endif

void setPace() {
    using Regs = Kvasir::Peripheral::DMA::Registers<>;
    // X / Y of clk_sys (RP2350 datasheet 12.6.8.1, RP2040 2.5.5.1)
    apply(write(Regs::TIMER0::x, Kvasir::Register::value<std::uint32_t, 1>()),
          write(Regs::TIMER0::y,
                Kvasir::Register::value<std::uint32_t, HW::clockSpeedValue / paceHz>()));
}

void erases() {
    std::array<std::byte, Region::pageBytes> page{};
    page.fill(std::byte{0x3C});
    auto const length = copyTime<pacedCopy>();
    Count      c{};
    auto       longest = 0us;
    for(std::uint32_t i = 0; i != 10; ++i) {
        round<pacedCopy>(c, length * (i + 1) / 16, [&] {
            static_cast<void>(Region::programPage(0, page));
        });
        round<pacedCopy>(c, length * (i + 1) / 16, [&] {
            static_cast<void>(Region::eraseSector(0));
        });
        longest = std::max(longest, Kvasir::Flash::opTimes().last);
    }
    UC_LOG_I("DMAPAUSE|the longest erase|{}", longest);
    report("programs and erases", c);
}

void othersGoOn() {
    using Timer = Kvasir::Peripheral::TIMER::Registers<0>;
    std::array<std::byte, Region::pageBytes> page{};
    page.fill(std::byte{0xC3});
    static_cast<void>(Region::programPage(0, page));
    stamps.fill(0);
    Dma::start<C::ch2, stampEvery>(Kvasir::busAddress(stamps.data()),
                                   Timer::TIMERAWL::Addr::value,
                                   stamps.size(),
                                   [] {});
    static_cast<void>(Region::eraseSector(0));
    auto const erase = Kvasir::Flash::opTimes().last;
    static_cast<void>(Dma::abort<C::ch2>());
    auto const    end     = std::ranges::find(stamps, 0U);
    std::uint32_t longest = 0;
    for(auto i = stamps.begin(); i != end && i + 1 != end; ++i) {
        longest = std::max(longest, *(i + 1) - *i);
    }
    auto const n = static_cast<std::uint32_t>(end - stamps.begin());
    UC_LOG_I("DMAPAUSE|{} time stamps over an erase of {}, the longest gap {}",
             n,
             erase,
             std::chrono::microseconds{longest});
    judge(n >= 2 && longest <= 40
            && std::chrono::microseconds{*(end - 1) - stamps[0]} >= erase * 9 / 10,
          "a channel that names no flash address goes on through an erase");
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("246_dma_flash_pause: the DMA reads the flash while it is erased");
    judge(Region::outsideImage(), "the sector lies behind the image");
    if(fail == 0) {
#ifdef KVASIR_CHIP_RP2350
        idleCommand();
    #ifdef EXAMPLES_DMA_FLASH_UNPAUSED
        unpaused();
    #endif
        commands("commands");
        slowFlash();
#endif
        setPace();
        erases();
        othersGoOn();
    }
    UC_LOG_I("DMAPAUSE|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
