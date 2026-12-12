// 14_multicore: both cores. Core 1 is brought up from its own Startup list, runs a task
// worker and rings a doorbell four times a second; core 0 posts work to it, gets the results
// back through futures, and counts the rings from an interrupt.
//
// What it shows
//   - CORE1_STACK_SIZE in CMakeLists.txt: sizes core 1's stack and defines KVASIR_MULTICORE,
//     which common/HWConfigCommon.hpp uses to pick the per-core log backend and the chip-wide
//     TIMER0 clock (SysTick is per core and cannot be read from the other one)
//   - Kvasir::Startup::SecondaryCore<&core1Main, ...>: core 1's Startup list, listed last in
//     core 0's, so core 1 is launched and configured before main() runs
//   - a fault handler on core 1's own stack, with a reserve smaller than the stack
//   - Kvasir::Multicore::TaskQueue: post a lambda on core 0, run it on core 1, get the result
//     through a Future - with a bounded wait, because the other core may be halted. A full
//     queue hands back an invalid Future (OverflowPolicyIgnore; the default asserts), which
//     both post sites check
//   - the wake-up from core 1: Kvasir::Sio::Doorbell<N> and DoorbellIrq on the RP2350, a
//     word in the SIO FIFO and FifoIsr on the RP2040, which has no doorbells
//   - Kvasir::Sio::cpuId(): which core am I
//   - logging from both cores: the printer shows the RTT buffer index per line, 2 and 3 are
//     core 1
//
// The rules: own, do not share; no chip-wide configuration from core 0 after launch; shared
// data through Kvasir::Atomic; never wait unbounded on the other core. The primitives are
// Kvasir_SDK's Multicore/TaskQueue.hpp and StartUp/SecondaryCore.hpp.
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <kvasir/Multicore/TaskQueue.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <span>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

// TIMER0: one counter for the chip, readable from both cores (HWConfigCommon.hpp).
using Clock = HW::TimerClock;

// Core 1's faults land on core 1's stack. The reserve (2 KB here) must fit inside
// CORE1_STACK_SIZE (8 KB); the default 16 KB would not.
using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

// Work core 0 hands to core 1. Fixed slots, no heap: a task's captures and its result each
// have a size limit, and both must be trivially copyable (indices and pointers to static
// objects, never owning handles). When every slot is taken, post() returns an invalid
// Future instead of asserting (the default policy): the caller checks valid() and decides.
struct Core1TasksConfig {
    static constexpr std::size_t slots       = 4;
    static constexpr std::size_t captureSize = 16;
    static constexpr std::size_t resultSize  = 8;
    using OverflowPolicy                     = Kvasir::Atomic::OverflowPolicyIgnore;
};

using Core1Tasks = Kvasir::Multicore::TaskQueue<Core1TasksConfig>;

namespace { [[KVASIR_CORE0_BSS]] std::atomic<std::uint32_t> rings{0}; }

// The heartbeat from core 1 to core 0. RP2350: doorbell 0, core 0 takes the sio_bell
// interrupt (DoorbellIrq<N, F, priority>: a sub-interrupt of the shared vector, the bell
// cleared before F runs). RP2040: no doorbells, so core 1 writes a word into
// the SIO FIFO and core 0 takes its FIFO interrupt (FifoIsr calls F while a word is waiting).
// Both are templates (the doorbell's number, a dummy for the FIFO) so that only the chosen
// one is ever instantiated: a Doorbell named outright would be checked on the RP2040 too.
constexpr bool hasDoorbells = !Kvasir::PinConfig::isRp2040(Kvasir::Chip::part);

template<unsigned N = 0>
struct DoorbellHeartbeat {
    using Bell = Kvasir::Sio::Doorbell<N>;

    static void ring() { Bell::ring(); }

    static void onIsr() { rings.fetch_add(1, std::memory_order_relaxed); }

    using Isr = Kvasir::Sio::DoorbellIrq<N, &onIsr, 3>;
};

template<bool = true>
struct FifoHeartbeat {
    static void ring() { Kvasir::Sio::Fifo::write(1); }

    static void onIsr() {
        while(Kvasir::Sio::Fifo::tryRead()) { rings.fetch_add(1, std::memory_order_relaxed); }
    }

    using Isr = Kvasir::Sio::FifoIsr<&onIsr, 3>;
};

using Heartbeat = std::conditional_t<hasDoorbells, DoorbellHeartbeat<>, FifoHeartbeat<>>;
using BellIsr   = Heartbeat::Isr;

[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main();

// How long core 0 waits for core 1 to come up. A count of milliseconds, not a duration: a
// std::chrono::duration is not a structural type, so it cannot be a template argument.
constexpr auto launchTimeoutMs = 2000;

// Core 1's Startup list. Everything in it belongs to core 1: init steps run there, ISRs go
// into core 1's vector table. LaunchTimeout bounds core 0's wait for core 1 to come up on a
// clock core 0 can read; Core1Tasks is listed for its primaryPrepare(), which frees every slot
// before a (re)launch.
using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, launchTimeoutMs>,
                                             Core1FaultHandler,
                                             Core1Tasks>;

// Core 0's list, with Core1 last: its runtimeInit launches core 1 after everything before it
// has run, and returns once core 1's list has completed.
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         BellIsr,
                                         Core1>;

namespace {
// Something for core 1 to chew on: a checksum over a table. The table is constexpr - built
// at compile time, in flash, complete before either core runs - so the task captures
// nothing, and core 1 cannot see it half filled the way a table written by main() could be.
constexpr auto table = [] {
    std::array<std::uint32_t, 1024> t{};
    for(std::size_t i = 0; i < t.size(); ++i) { t[i] = static_cast<std::uint32_t>(i * 7); }
    return t;
}();

constexpr std::uint32_t checksum(std::span<std::uint32_t const> data) {
    return std::ranges::fold_left(data, std::uint32_t{0}, [](std::uint32_t sum, std::uint32_t v) {
        return sum * 31 + v;
    });
}

// The right answer, known at build time: what core 1 sends back is checked against it.
constexpr auto expected = checksum(table);
static_assert(expected != 0);
}   // namespace

// Runs on core 1 once its Startup list has completed. No StackProtector here: core 1's stack
// is filled with a pattern at launch and Core1::stackHighWater() reads how much was used.
[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main() {
    UC_LOG_I("hello from core {}", Kvasir::Sio::cpuId());

    constexpr auto   ringPeriod = 250ms;
    HW::Every<Clock> ring{ringPeriod, Clock::now() + ringPeriod};

    while(true) {
        // One posted task per turn, if there is one. Core1Tasks::run() would be the
        // dedicated-worker form (it sleeps in wfe() between tasks).
        Core1Tasks::turn();

        if(ring.due()) { Heartbeat::ring(); }
    }
}

int main() {
    HW::logBoardBanner();
    UC_LOG_I("14_multicore: core {} up, core 1 running: {}, stack {} bytes",
             Kvasir::Sio::cpuId(),
             Core1::running(),
             Core1::stackSize());

    constexpr auto   period = 1s;
    HW::Every<Clock> tick{period, Clock::now() + period};
    std::uint32_t    seenRings = 0;
    std::uint32_t    round     = 0;

    while(true) {
        // Every ring from core 1 toggles the LED - from core 0, which owns the pin. Once per
        // ring, not once per observed change: a turn that sees two rings toggles twice.
        auto const r = rings.load(std::memory_order_relaxed);
        while(seenRings != r) {
            ++seenRings;
            apply(toggle(HW::Pin::led{}));
        }

        if(tick.due()) {
            ++round;

            // A task with a result: the lambda runs on core 1, the future is core 0's handle.
            // The wait is bounded - a halted core 1 must not hang core 0 with it. An invalid
            // future means no slot was free: four are plenty here, so that is worth a line.
            constexpr auto answerWithin = 20ms;
            auto           future       = Core1Tasks::post([] { return checksum(table); });
            auto const     t0           = Clock::now();
            if(!future.valid()) {
                UC_LOG_W("round {}: no free task slot for the checksum", round);
            } else if(future.waitUntil(t0 + answerWithin)) {
                auto const roundTrip
                  = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
                auto const answer = future.get();
                UC_LOG_I(
                  "round {}: core 1 says checksum {:#010x} ({} round trip), expected {:#010x} "
                  "({}), {} rings so far, core 1 stack high water {} bytes",
                  round,
                  answer,
                  roundTrip,
                  expected,
                  answer == expected ? std::string_view{"match"} : std::string_view{"MISMATCH"},
                  seenRings,
                  Core1::stackHighWater());
            } else {
                UC_LOG_W("round {}: core 1 did not answer within {}", round, answerWithin);
            }

            // Fire and forget: a task whose future is dropped still runs; valid() is still
            // the one word that says whether it was queued at all.
            auto const posted = Core1Tasks::post(
              [] { UC_LOG_I("this line was logged by core {}", Kvasir::Sio::cpuId()); });
            if(!posted.valid()) { UC_LOG_W("round {}: no free task slot for the log line", round); }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
