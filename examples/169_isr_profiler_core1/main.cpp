// 169_isr_profiler_core1: the ISR profiler on both cores. Each core runs its own SysTick (core 0 at 1 kHz, core 1 at
// 2 kHz, on the core clock) and lists Kvasir::Startup::IsrProfiling for that vector in its own Startup list. After
// two seconds core 0 reads both cores' profiles and judges them: PROFILE|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Startup::IsrProfiling<Policy> in a SecondaryCore's list: core 1's vector table gets the wrapper, core 1
//     starts its own DWT cycle counter (each Cortex-M33 has its own, in its private peripheral bus) in the entry's
//     preEnableRuntimeInit, before core 1's interrupts are enabled
//   - the statistics are keyed by core: SysTick is exception -1 on both cores, and the two records stay apart
//     (core 1's count is twice core 0's)
//   - isrProfiles<Startup>() and isrProfiles<Core1>(): either core's profiles, read here from core 0
//   - DWT CYCCNT is the time source, which the RP2040's Cortex-M0+ does not have: RP2350 only, like 78 and 143
#include "Board.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

// TIMER0: the chip-wide clock (HWConfigCommon.hpp); SysTick is per core and each core's is its own here.
using Clock = HW::TimerClock;

namespace Isrs {
void onCore0Tick();
void onCore1Tick();
}   // namespace Isrs

namespace {
std::atomic<std::uint32_t> core0Ticks{0};
std::atomic<std::uint32_t> core1Ticks{0};

using SystickIndex = std::decay_t<decltype(Kvasir::Interrupt::systick)>;
}   // namespace

// A core's own SysTick on the core clock, RateHz interrupts a second, in that core's Startup list.
template<std::uint32_t RateHz, Kvasir::Nvic::IsrFunctionPointer Handler>
struct CoreTick {
    using Regs = Kvasir::Peripheral::SYSTICK::Registers<>;

    static constexpr std::uint32_t reload
      = static_cast<std::uint32_t>(HW::clockSpeedValue / RateHz) - 1U;
    static_assert(reload < (1U << 24),
                  "SysTick's reload is 24 bits");

    static constexpr auto initStepPeripheryConfig
      = list(write(Regs::CSR::ENABLEValC::counter_is_disabled),
             write(Regs::CSR::CLKSOURCEValC::processor),
             write(Regs::RVR::reload, Kvasir::Register::value<reload>()),
             write(Regs::CVR::current, Kvasir::Register::value<0>()));

    static constexpr auto initStepInterruptConfig
      = list(Kvasir::Nvic::makeSetPriority<2>(Kvasir::Interrupt::systick),
             Kvasir::Nvic::makeClearPending(Kvasir::Interrupt::systick));

    static constexpr auto initStepPeripheryEnable
      = list(write(Regs::CSR::TICKINTValC::interrupt_enabled),
             write(Regs::CSR::ENABLEValC::counter_is_operating),
             Kvasir::Nvic::makeEnable(Kvasir::Interrupt::systick));

    using Isr = Kvasir::Nvic::Isr<Handler, SystickIndex>;
};

constexpr std::uint32_t core0Rate = 1000;
constexpr std::uint32_t core1Rate = 2000;

using Core0Tick = CoreTick<core0Rate, &Isrs::onCore0Tick>;
using Core1Tick = CoreTick<core1Rate, &Isrs::onCore1Tick>;

// one policy for both lists: SysTick only
using Policy = Kvasir::Startup::ProfileIndicesPolicy<Kvasir::Interrupt::systick>;

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main();

using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, 2000>,
                                             Core1FaultHandler,
                                             Core1Tick,
                                             Kvasir::Startup::IsrProfiling<Policy>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Core0Tick,
                                         Kvasir::Startup::IsrProfiling<Policy>,
                                         Core1>;

static_assert(Kvasir::Startup::isrProfiledCount<Startup> == 1
                && Kvasir::Startup::isrProfiledCount<Core1> == 1,
              "one profiled vector per core");

namespace Isrs {
void onCore0Tick() {
    auto const n = core0Ticks.fetch_add(1, std::memory_order_relaxed) + 1;
    if(n % 500 == 0) { apply(toggle(HW::Pin::led{})); }
}

[[KVASIR_CORE1_CODE]] void onCore1Tick() { core1Ticks.fetch_add(1, std::memory_order_relaxed); }
}   // namespace Isrs

[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main() {
    while(true) { asm volatile("wfi"); }
}

namespace {
constexpr auto runFor = 2s;

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    (good ? ok : fail) += 1;
    UC_LOG_I("PROFILE|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

void logRow(unsigned                                   core,
            Kvasir::Startup::IsrProfileSnapshot const& p) {
    UC_LOG_I(
      "PROFILE|ROW|core {}|irq {}|{} calls|every {} / {} / {} cycles|inside {} / {} / {} cycles",
      core,
      p.isrIndex,
      p.callCount,
      p.minIntervalCycles,
      p.avgIntervalCycles,
      p.maxIntervalCycles,
      p.minDurationCycles,
      p.avgDurationCycles,
      p.maxDurationCycles);
}

// within 1 % of the expected interval in core cycles
bool near(std::uint32_t measured,
          std::uint32_t expected) {
    auto const d = measured > expected ? measured - expected : expected - measured;
    return d * 100 <= expected;
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "169_isr_profiler_core1: SysTick profiled on both cores, core 0 at {} Hz, core 1 at {} Hz, "
      "{} Hz core "
      "clock",
      core0Rate,
      core1Rate,
      HW::clockSpeedValue);

    auto const start0 = Kvasir::Startup::isrProfiles<Startup>()[0].callCount;
    auto const start1 = Kvasir::Startup::isrProfiles<Core1>()[0].callCount;
    auto const until  = Clock::now() + runFor;
    while(Clock::now() < until) {
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }

    auto const p0 = Kvasir::Startup::isrProfiles<Startup>()[0];
    auto const p1 = Kvasir::Startup::isrProfiles<Core1>()[0];
    logRow(0, p0);
    logRow(1, p1);

    auto const calls0 = p0.callCount - start0;
    auto const calls1 = p1.callCount - start1;
    UC_LOG_I("PROFILE|WINDOW|core 0 {} calls|core 1 {} calls|in {}", calls0, calls1, runFor);

    judge(p0.isrIndex == SystickIndex::value && p1.isrIndex == SystickIndex::value,
          "both rows are SysTick");
    judge(calls0 >= 1990 && calls0 <= 2010, "core 0's record counts core 0's ticks");
    judge(calls1 >= 3980 && calls1 <= 4020,
          "core 1's record counts core 1's ticks, apart from core 0's");
    judge(near(p0.avgIntervalCycles, Core0Tick::reload + 1), "core 0's interval is its reload");
    judge(near(p1.avgIntervalCycles, Core1Tick::reload + 1),
          "core 1's counter runs: its interval is its reload");
    judge(p1.minDurationCycles != 0 && p1.minDurationCycles <= p1.maxDurationCycles,
          "core 1's durations are read");
    UC_LOG_I("PROFILE|DONE|ok={}|fail={}", ok, fail);

    // a clock read in the loop: a loop of StackProtector::turn() alone may be assumed to end (no side effect)
    while(true) {
        (void)Clock::now();
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
