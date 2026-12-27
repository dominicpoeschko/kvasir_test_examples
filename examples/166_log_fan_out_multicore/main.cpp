// 166_log_fan_out_multicore: a fan-out log backend (uc_log::FanOutBackendMulticore) fed by both cores and an interrupt
// on each. The backend is this example's own (Backend.hpp, EXAMPLES_LOG_BACKEND_HEADER): a two-core RTT backend and a
// counter per core and context. Judges itself: FANMC|DONE|ok=..|fail=..
//
// What it shows
//   - FanOutBackendMulticore<CoreId, Primary, Others...>: one record of either core, from thread or interrupt, reaches
//     every sink whole, and the fan-out's own per-context state is kept per core
//   - the per-core ISR contract handed on: the RTT primary's SingleLevel contract and its perCoreIsrContexts reach
//     Startup through the fan-out, so core 0's alarm at level 3 and core 1's SysTick at level 2 are fine - one level
//     per core. Behind one core's contexts (-DEXAMPLE166_SHARED_CONTEXTS) the fan-out refuses the primary.
//   - losses stay with the primary, per core: a burst on core 1 overflows its 4 KiB thread ring, the counter still
//     gets every record, the "⚠ N log records lost" line lands on core 1's ring alone, and core 0's rings lose nothing
#include "Board.hpp"
#include "Periodic.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <initializer_list>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::TimerClock;

static_assert(HW::ComBackend::perCoreIsrContexts,
              "the RTT backend's per-core contexts, handed on");
static_assert(HW::ComBackend::singleIsrPriorityLevel,
              "the RTT backend's SingleLevel contract, handed on");

namespace {
constexpr std::uint32_t threadRecords = 50;     // per core
constexpr std::uint32_t isrRecords    = 20;     // per core
constexpr std::uint32_t burst         = 1000;   // core 1, far more than its 4 KiB thread ring holds
// each burst record carries this payload: bytes faster than a printer reads them, on the RP2350 too (400 small
// records - and 4000 - drained as fast as core 1 wrote them there, nothing lost)
constexpr std::string_view payload
  = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcd"
    "ef";

std::atomic<std::uint32_t> core0IsrLogged{0};
std::atomic<std::uint32_t> core1IsrLogged{0};
std::atomic<bool>          core1IsrRun{false};
// core 0 -> core 1: the phase to run (1 records, 2 burst); core 1 -> core 0: the phase it finished
std::atomic<std::uint32_t> core1Go{0};
std::atomic<std::uint32_t> core1Done{0};
}   // namespace

namespace Isrs {
void onAlarm();
void onCore1Tick();
}   // namespace Isrs

// core 0: a TIMER0 alarm at the default priority (level 3)
using Core0Alarm = Kvasir::Timer::Alarm<Clock, 0, &Isrs::onAlarm>;

// core 1: its own SysTick at priority 2, every 1 ms on the core clock (TIMER0 belongs to core 0's list)
struct Core1Tick {
    using Regs = Kvasir::Peripheral::SYSTICK::Registers<>;

    static constexpr std::uint32_t reload
      = static_cast<std::uint32_t>(HW::clockSpeedValue / 1000) - 1U;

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

    using Isr
      = Kvasir::Nvic::Isr<&Isrs::onCore1Tick, std::decay_t<decltype(Kvasir::Interrupt::systick)>>;
};

namespace Isrs {
// IsrRecords info records from core 0's alarm, 5 ms apart
void onAlarm() {
    auto const n = core0IsrLogged.load(std::memory_order_relaxed) + 1;
    core0IsrLogged.store(n, std::memory_order_relaxed);
    UC_LOG_I("FANMC|ISR|core 0|{}", n);
    if(n < isrRecords) { Core0Alarm::arm(Clock::now() + 5ms); }
}

// IsrRecords info records from core 1's SysTick, every 5th tick, once core 1 lets it
void onCore1Tick() {
    static std::uint32_t ticks = 0;
    if(!core1IsrRun.load(std::memory_order_relaxed)) { return; }
    ticks = ticks + 1;
    if(ticks % 5 != 0) { return; }
    auto const n = core1IsrLogged.load(std::memory_order_relaxed) + 1;
    if(n > isrRecords) { return; }
    core1IsrLogged.store(n, std::memory_order_relaxed);
    UC_LOG_I("FANMC|ISR|core 1|{}", n);
}
}   // namespace Isrs

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

[[noreturn]] void core1Main();

using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, 2000>,
                                             Core1FaultHandler,
                                             Core1Tick>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Core0Alarm,
                                         Core1>;

[[noreturn]] void core1Main() {
    std::uint32_t done = 0;
    while(true) {
        auto const phase = core1Go.load(std::memory_order_acquire);
        if(phase == done) { continue; }
        if(phase == 1) {
            for(std::uint32_t i = 0; i < threadRecords; ++i) {
                UC_LOG_I("FANMC|THREAD|core 1|{}", i + 1);
            }
            core1IsrRun.store(true, std::memory_order_relaxed);
        } else if(phase == 2) {
            for(std::uint32_t i = 0; i < burst; ++i) {
                UC_LOG_I("FANMC|BURST|core 1|{} of {}|{}", i + 1, burst, payload);
            }
        } else if(phase == 3) {
            // the printer has emptied the ring: this record and the lost line in front of it fit
            UC_LOG_I("FANMC|BURST|core 1|after the burst");
        }
        done = phase;
        core1Done.store(phase, std::memory_order_release);
    }
}

namespace {
using Rtt = Fan::Rtt;

// rings of the RTT backend (Backend.hpp)
constexpr std::size_t core0Thread = 0;
constexpr std::size_t core0Isr    = 1;
constexpr std::size_t core1Thread = 2;
constexpr std::size_t core1Isr    = 3;

std::uint32_t lost(std::size_t ring) { return Rtt::lossLedger.rings[ring].lost; }

std::uint32_t reported(std::size_t ring) { return Rtt::lossLedger.rings[ring].reported; }

std::uint32_t counted(std::size_t slot) { return Fan::Counter::records[slot]; }

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    (good ? ok : fail) += 1;
    UC_LOG_I("FANMC|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

void waitFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {}
}

bool waitForCore1(std::uint32_t phase) {
    auto const until = Clock::now() + 2s;
    while(core1Done.load(std::memory_order_acquire) != phase) {
        if(Clock::now() >= until) { return false; }
    }
    return true;
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I("166_log_fan_out_multicore: core 1 running: {}", Core1::running());
    // the burst below is meant to lose against a reading printer
    (void)Kvasir::AnnouncedReset::waitForPrinter(3s);
    waitFor(200ms);

    // 1: both cores' threads and one interrupt per core, at once: every record counted where it was logged
    {
        auto const t1 = counted(2);
        auto const i0 = counted(1);
        auto const i1 = counted(3);
        core1Go.store(1, std::memory_order_release);
        Core0Alarm::arm(Clock::now() + 5ms);
        auto const t0 = counted(0);
        for(std::uint32_t i = 0; i < threadRecords; ++i) {
            UC_LOG_I("FANMC|THREAD|core 0|{}", i + 1);
        }
        auto const core0ThreadCount = counted(0) - t0;
        auto const core1Ready       = waitForCore1(1);
        waitFor(isrRecords * 5ms * 5
                + 50ms);   // core 1's ISR logs every 5 ms, core 0's alarm every 5 ms
        UC_LOG_I("FANMC|COUNT|core 0 thread {}|core 0 ISR {}|core 1 thread {}|core 1 ISR {}",
                 core0ThreadCount,
                 counted(1) - i0,
                 counted(2) - t1,
                 counted(3) - i1);
        judge(core1Ready, "1|core 1 ran its phase");
        judge(core0ThreadCount == threadRecords, "1|core 0's thread records counted on core 0");
        judge(counted(2) - t1 == threadRecords, "1|core 1's thread records counted on core 1");
        judge(counted(1) - i0 == isrRecords, "1|core 0's interrupt records counted on core 0");
        judge(counted(3) - i1 == isrRecords, "1|core 1's interrupt records counted on core 1");
    }

    // 2: a burst on core 1 its 4 KiB thread ring cannot hold
    {
        auto const lostCore0 = lost(core0Thread) + lost(core0Isr);
        auto const lost1     = lost(core1Thread);
        auto const c1        = counted(2);
        core1Go.store(2, std::memory_order_release);
        auto const core1Ready = waitForCore1(2);
        auto const lostBurst  = lost(core1Thread) - lost1;
        UC_LOG_I("FANMC|BURST|done: counter {} of {}, core 1 thread ring lost {}",
                 counted(2) - c1,
                 burst,
                 lostBurst);
        judge(core1Ready, "2|core 1 ran its burst");
        judge(counted(2) - c1 == burst,
              "2|the counter got every burst record, the RTT backend's losses aside");
        // how many depends on the reader alone (core 1 writes faster than any debug probe reads)
        judge(lostBurst < burst,
              "2|core 1's thread ring (4 KiB) kept what a reader took of the burst");
        judge(lost(core0Thread) + lost(core0Isr) == lostCore0, "2|core 0's rings lost nothing");
    }

    // 3: the next record on core 1 carries its lost line, to the RTT backend alone
    {
        waitFor(100ms);
        auto const c2 = counted(2);
        core1Go.store(3, std::memory_order_release);
        auto const core1Ready = waitForCore1(3);
        judge(core1Ready && counted(2) - c2 == 1,
              "3|the lost line went to the RTT backend alone (counter: 1, not 2)");
        bool announced = true;
        for(std::size_t const r : {core0Thread, core0Isr, core1Thread, core1Isr}) {
            announced = announced && reported(r) == lost(r);
        }
        judge(announced, "3|every loss announced, on its own core's ring");
    }

    UC_LOG_I("FANMC|DONE|ok={}|fail={}", ok, fail);
    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
