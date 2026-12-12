// 192_scratch_bank_contention: does the RP2040's SRAM4 bank give core 1 a quieter memory than the striped SRAM0..3,
// and does an interrupt handler copied to SRAM5 enter more evenly than one in flash? The measurement of
// plans/modm_ideas/01_rp_scratch_banks.md step 0 for the RP2040 (its RP2350 half is in that plan).
//
// What it shows
//   - SCRATCH_BANKS in CMakeLists.txt: KVASIR_CORE1_BSS puts core 1's working set into SRAM4 (zeroed at boot),
//     KVASIR_CORE0_CODE copies an interrupt handler into SRAM5; the same data in a plain array lands in the striped
//     SRAM0..3 (RP2040 datasheet 2.6.2)
//   - the bus fabric's performance counters (BUSCTRL PERFCTR0..3 / PERFSEL0..3, datasheet 2.1.1.2 and Table 9):
//     a Startup entry whose powerClockEnable takes BUSCTRL out of reset (FirstInitStep holds every block of
//     chip/Blocks.hpp in reset), then "contested" events per SRAM bank - accesses that waited for another master
//   - core 1 timing a load/add/store kernel over 2 KiB while core 0 does nothing, runs a memset over 64 KiB, or runs
//     that memset with a DMA channel copying 16 KiB back to back; the request and the answer go through the SIO FIFO,
//     so the handshake itself touches no SRAM
//   - interrupt entry jitter without a cycle counter (the Cortex-M0+ has no DWT): a TIMER0 alarm every 100 us, the
//     handler reads SysTick's current value itself (free running on the core clock, no interrupt), so the spread of
//     the interval between two entries is the spread of the entry latency, in core cycles
//
// One sample = 1000 passes of the kernel; 7 samples per case, min / median / max. The counters are cleared before a
// sample and read after it, the median of the 7 is logged. Numbers: release_log; judge the build with sanitize.
#include "Board.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chip/Blocks.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Hal/Block.hpp>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <peripherals/BUSCTRL.hpp>
#include <span>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

// TIMER0: one microsecond counter for the chip, readable from both cores.
using Clock = HW::TimerClock;

namespace {
constexpr std::size_t   kernelWords   = 512;   // 2 KiB, half of the 4 KiB bank
constexpr std::uint32_t kernelPasses  = 1000;
constexpr std::size_t   samples       = 7;
constexpr std::size_t   memsetBytes   = 64 * 1024;
constexpr std::size_t   memsetChunk   = 1024;   // core 0 looks at the DMA between two chunks
constexpr std::size_t   dmaWords      = 4096;   // 16 KiB a transfer
constexpr auto          alarmPeriod   = 100us;
constexpr std::size_t   jitterEntries = 1000;
static_assert(memsetBytes % memsetChunk == 0);

// Core 1's working set: once in the striped banks, once in SRAM4.
std::array<std::uint32_t, kernelWords>                      stripedSet{};
[[KVASIR_CORE1_BSS]] std::array<std::uint32_t, kernelWords> scratchSet{};

// Core 0's load: the memset target and the DMA's two buffers, all striped.
std::array<std::uint8_t, memsetBytes> memsetArea{};
std::array<std::uint32_t, dmaWords>   dmaSource{};
std::array<std::uint32_t, dmaWords>   dmaDestination{};
}   // namespace

// ---- the bus fabric's counters ----

// FirstInitStep keeps BUSCTRL in reset; this entry's powerClockEnable is the gate every later write into it needs.
struct BusPerf {
    using Regs = Kvasir::Peripheral::BUSCTRL::Registers<>;
    using Row  = Kvasir::Rp::Block<Regs>;

    static constexpr auto powerClockEnable = Kvasir::MPL::list(clear(Row::reset));

    static void runtimeInit() { Row::waitResetDone(); }

    // Set A: the four striped banks, contested accesses (Table 9: 0x0e, 0x0c, 0x0a, 0x08).
    static void selectStriped() {
        apply(write(Regs::PERFSEL0::PERFSEL0ValC::sram0_contested),
              write(Regs::PERFSEL1::PERFSEL1ValC::sram1_contested),
              write(Regs::PERFSEL2::PERFSEL2ValC::sram2_contested),
              write(Regs::PERFSEL3::PERFSEL3ValC::sram3_contested));
    }

    // Set B: SRAM4 contested and all, SRAM5 contested and all (0x06, 0x07, 0x04, 0x05).
    static void selectScratch() {
        apply(write(Regs::PERFSEL0::PERFSEL0ValC::sram4_contested),
              write(Regs::PERFSEL1::PERFSEL1ValC::sram4),
              write(Regs::PERFSEL2::PERFSEL2ValC::sram5_contested),
              write(Regs::PERFSEL3::PERFSEL3ValC::sram5));
    }

    // "Write any value to clear" (datasheet 2.1.1.2): the SVD marks the field one-to-clear.
    static void clearAll() {
        apply(Kvasir::Register::reset(Regs::PERFCTR0::perfctr0),
              Kvasir::Register::reset(Regs::PERFCTR1::perfctr1),
              Kvasir::Register::reset(Regs::PERFCTR2::perfctr2),
              Kvasir::Register::reset(Regs::PERFCTR3::perfctr3));
    }

    static std::array<std::uint32_t,
                      4>
    readAll() {
        auto const v = apply(read(Regs::PERFCTR0::perfctr0),
                             read(Regs::PERFCTR1::perfctr1),
                             read(Regs::PERFCTR2::perfctr2),
                             read(Regs::PERFCTR3::perfctr3));
        return {static_cast<std::uint32_t>(get<0>(v)),
                static_cast<std::uint32_t>(get<1>(v)),
                static_cast<std::uint32_t>(get<2>(v)),
                static_cast<std::uint32_t>(get<3>(v))};
    }

    // 24-bit saturating counters: a reading of all ones is "at least that many".
    static constexpr std::uint32_t saturated = (1U << 24) - 1;
};

// ---- SysTick as a free-running cycle counter on core 0 ----

// Full 24-bit reload, the core clock, no interrupt: the handler reads CVR itself.
struct CycleCounter {
    using Regs = Kvasir::Peripheral::SYSTICK::Registers<>;

    static constexpr std::uint32_t reload
      = (1U << 24) - 1;   // SYST_RVR.RELOAD is bits 23:0 (ARM DDI0419E B3.3.4)

    static constexpr auto initStepPeripheryConfig
      = list(write(Regs::CSR::ENABLEValC::counter_is_disabled),
             write(Regs::CSR::CLKSOURCEValC::processor),
             write(Regs::RVR::reload, Kvasir::Register::value<reload>()),
             write(Regs::CVR::current, Kvasir::Register::value<0>()));

    static constexpr auto initStepPeripheryEnable
      = list(write(Regs::CSR::ENABLEValC::counter_is_operating));

    // SysTick counts down: the cycles from `earlier` to `later`, across at most one reload.
    static constexpr std::uint32_t between(std::uint32_t earlier,
                                           std::uint32_t later) {
        return (earlier - later) & reload;
    }
};

// ---- the interrupt case ----

namespace Jitter {
void                       inFlash();
[[KVASIR_CORE0_CODE]] void inScratch();

namespace {
    // Written by the handler only while `collecting`, read by main after it cleared the flag.
    std::array<std::uint32_t, jitterEntries> intervals{};
    std::atomic<std::uint32_t>               count{0};
    std::atomic<bool>                        collecting{false};
    std::uint32_t                            last{};
    Clock::time_point                        next{};
}   // namespace
}   // namespace Jitter

using FlashAlarm   = Kvasir::Timer::Alarm<Clock, 0, &Jitter::inFlash, 0>;
using ScratchAlarm = Kvasir::Timer::Alarm<Clock, 1, &Jitter::inScratch, 0>;

namespace Jitter {
// One body for both: the same instructions, once in flash (through the XIP cache) and once copied to SRAM5. The
// vector table entry is the alarm driver's onIsr, in flash for both; what differs is the handler's own code.
template<typename Alarm>
[[gnu::always_inline]] inline void entry() {
    auto const now
      = static_cast<std::uint32_t>(get<0>(apply(read(CycleCounter::Regs::CVR::current))));
    if(collecting.load(std::memory_order_relaxed)) {
        auto const n = count.load(std::memory_order_relaxed);
        // Entry 0 follows the arm from thread mode, so the interval to entry 1 is not a period: kept out.
        if(n >= 2 && n <= jitterEntries + 1) {
            intervals[n - 2] = CycleCounter::between(last, now);
        }
        if(n <= jitterEntries + 1) { count.store(n + 1, std::memory_order_relaxed); }
    }
    last = now;
    next += alarmPeriod;
    Alarm::arm(next);
}

void inFlash() { entry<FlashAlarm>(); }

void inScratch() { entry<ScratchAlarm>(); }
}   // namespace Jitter

// ---- DMA for the third load case ----

struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

namespace {
constexpr auto dmaChannel = Dma::Channel::ch0;

constexpr Kvasir::DMA::ChannelConfig copy{.priority       = Dma::Priority::low,
                                          .trigger        = Dma::TriggerSource::permanent,
                                          .size           = Dma::TransferSize::size32,
                                          .incrementRead  = true,
                                          .incrementWrite = true};
}   // namespace

// ---- core 1 ----

[[noreturn]] void core1Main();

constexpr auto launchTimeoutMs = 2000;

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 1024, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, launchTimeoutMs>,
                                             Core1FaultHandler>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         BusPerf,
                                         CycleCounter,
                                         Dma,
                                         FlashAlarm,
                                         ScratchAlarm,
                                         Core1>;

namespace {
// The request core 0 sends core 1: which working set. The answer: the sample's time in microseconds.
enum class Placement : std::uint32_t { striped = 1, scratch = 2 };

constexpr std::string_view name(Placement p) {
    return p == Placement::striped ? "striped" : "SRAM4";
}

// Load, add one, store, over the whole set, kernelPasses times. Through Kvasir::Memory (volatile underneath): every
// access goes to the bus.
[[gnu::noinline]] void kernel(std::span<std::uint32_t> set) {
    Kvasir::Memory::Words<std::uint32_t> const words{std::bit_cast<std::uintptr_t>(set.data())};
    for(std::uint32_t pass = 0; pass != kernelPasses; ++pass) {
        for(std::size_t i = 0; i != set.size(); ++i) { words.store(i, words.load(i) + 1); }
    }
}
}   // namespace

[[noreturn]] void core1Main() {
    while(true) {
        auto const request = Kvasir::Sio::Fifo::tryRead();
        if(!request) { continue; }
        auto const set = *request == std::to_underlying(Placement::scratch) ? std::span{scratchSet}
                                                                            : std::span{stripedSet};
        auto const t0  = Clock::now();
        kernel(set);
        auto const us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
        Kvasir::Sio::Fifo::write(static_cast<std::uint32_t>(us.count()));
    }
}

// ---- core 0 ----

namespace {
enum class Load : std::uint8_t { idle, memset, memsetDma };

constexpr std::string_view name(Load l) {
    switch(l) {
    case Load::idle:      return "idle";
    case Load::memset:    return "memset 64 KiB";
    case Load::memsetDma: return "memset + DMA 16 KiB";
    }
    std::unreachable();
}

constexpr std::array allLoads{Load::idle, Load::memset, Load::memsetDma};

// Keep the DMA channel busy: restart it whenever it is done. A refused start is counted, never ignored silently.
std::uint32_t dmaRefused = 0;

void feedDma() {
    if(!Dma::ready<dmaChannel>()) { return; }
    if(!Dma::start<dmaChannel, copy>(std::span<std::uint32_t>{dmaDestination},
                                     std::span<std::uint32_t>{dmaSource},
                                     [] {}))
    {
        ++dmaRefused;
    }
}

// One chunk of the memset, a different byte each time so the stores cannot be dropped.
std::size_t  memsetAt   = 0;
std::uint8_t memsetByte = 0;

void fillMemsetChunk() {
    std::ranges::fill(std::span{memsetArea}.subspan(memsetAt, memsetChunk), memsetByte);
    asm volatile("" : : "r"(memsetArea.data()) : "memory");
    memsetAt = (memsetAt + memsetChunk) % memsetBytes;
    if(memsetAt == 0) { ++memsetByte; }
}

// Run the load until core 1 answers. Idle polls the SIO FIFO alone, which is not SRAM.
std::uint32_t runUntilAnswer(Load load) {
    while(true) {
        if(auto const answer = Kvasir::Sio::Fifo::tryRead()) { return *answer; }
        if(load == Load::idle) { continue; }
        if(load == Load::memsetDma) { feedDma(); }
        fillMemsetChunk();
    }
}

void drainDma() {
    auto const until = Clock::now() + 10ms;
    while(!Dma::ready<dmaChannel>() && Clock::now() < until) {}
    if(!Dma::ready<dmaChannel>() && !Dma::abort<dmaChannel>()) {
        UC_LOG_E("DMA channel did not drain");
    }
}

template<std::size_t N>
std::uint32_t median(std::array<std::uint32_t,
                                N> v) {
    std::ranges::sort(v);
    return v[N / 2];
}

struct Case {
    std::array<std::uint32_t, samples> us{};
    std::array<std::uint32_t, 4>       counters{};   // the medians
    bool                               saturated{};
};

Case measure(Placement placement,
             Load      load,
             bool      stripedCounters) {
    if(stripedCounters) {
        BusPerf::selectStriped();
    } else {
        BusPerf::selectScratch();
    }
    Case                                              c;
    std::array<std::array<std::uint32_t, samples>, 4> perCounter{};
    for(std::size_t s = 0; s != samples; ++s) {
        BusPerf::clearAll();
        Kvasir::Sio::Fifo::write(std::to_underlying(placement));
        c.us[s]             = runUntilAnswer(load);
        auto const counters = BusPerf::readAll();
        for(std::size_t k = 0; k != 4; ++k) {
            perCounter[k][s] = counters[k];
            c.saturated      = c.saturated || counters[k] == BusPerf::saturated;
        }
    }
    drainDma();
    for(std::size_t k = 0; k != 4; ++k) { c.counters[k] = median(perCounter[k]); }
    std::ranges::sort(c.us);
    return c;
}

void kernelCases() {
    for(auto const load : allLoads) {
        for(auto const placement : {Placement::striped, Placement::scratch}) {
            auto const a = measure(placement, load, true);
            auto const b = measure(placement, load, false);
            UC_LOG_I(
              "SCRATCH|KERNEL|{}|{}|{}us / {}us / {}us|contested sram0..3 {} {} {} {}|sram4 {} of "
              "{}|sram5 "
              "{} of {}{}",
              name(placement),
              name(load),
              a.us.front(),
              a.us[samples / 2],
              a.us.back(),
              a.counters[0],
              a.counters[1],
              a.counters[2],
              a.counters[3],
              b.counters[0],
              b.counters[1],
              b.counters[2],
              b.counters[3],
              a.saturated || b.saturated ? std::string_view{"|SATURATED"} : std::string_view{});
        }
    }
}

// The alarm runs while core 0's main loop carries `load`; jitterEntries intervals, then min / median / p99 / max.
template<typename Alarm>
void jitterCase(std::string_view where,
                Load             load) {
    Jitter::count.store(0, std::memory_order_relaxed);
    Jitter::next = Clock::now() + alarmPeriod;
    Alarm::arm(Jitter::next);
    Jitter::collecting.store(true, std::memory_order_relaxed);
    while(Jitter::count.load(std::memory_order_relaxed) <= jitterEntries + 1) {
        if(load == Load::memsetDma) { feedDma(); }
        if(load != Load::idle) { fillMemsetChunk(); }
    }
    Jitter::collecting.store(false, std::memory_order_relaxed);
    Alarm::disarm();
    drainDma();

    // Where the extremes sit in the run: one short interval right after one long one is one late entry.
    auto const minAt = std::ranges::min_element(Jitter::intervals) - Jitter::intervals.begin();
    auto const maxAt = std::ranges::max_element(Jitter::intervals) - Jitter::intervals.begin();
    auto       v     = Jitter::intervals;
    std::ranges::sort(v);
    UC_LOG_I(
      "SCRATCH|ISR|handler in {}|{}|interval {} / {} / {} / {} cycles (min / median / p99 / "
      "max)|spread {}|"
      "min at #{}, max at #{}",
      where,
      name(load),
      v.front(),
      v[jitterEntries / 2],
      v[jitterEntries * 99 / 100],
      v.back(),
      v.back() - v.front(),
      minAt,
      maxAt);
}

void jitterCases() {
    for(auto const load : {Load::idle, Load::memsetDma}) {
        jitterCase<FlashAlarm>("flash", load);
        jitterCase<ScratchAlarm>("SRAM5", load);
    }
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "192_scratch_bank_contention: core 1 kernel over {} words x {} passes, {} samples a case; "
      "alarm every {}",
      kernelWords,
      kernelPasses,
      samples,
      alarmPeriod);
    UC_LOG_I("SCRATCH|SETS|striped at {:#x}|SRAM4 at {:#x}",
             reinterpret_cast<std::uintptr_t>(stripedSet.data()),
             reinterpret_cast<std::uintptr_t>(scratchSet.data()));

    std::uint32_t round = 0;
    while(true) {
        ++round;
        apply(set(HW::Pin::led{}));
        kernelCases();
        jitterCases();
        apply(clear(HW::Pin::led{}));
        UC_LOG_I("SCRATCH|DONE|round={}|dma refused={}", round, dmaRefused);

        auto const pause = Clock::now() + 2s;
        while(Clock::now() < pause) {
            StackProtector::turn();
            Startup::runChipEntries<
              Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
        }
    }
}

template struct Kvasir::Startup::Start<Startup>;
