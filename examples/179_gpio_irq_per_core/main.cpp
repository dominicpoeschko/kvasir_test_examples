// 179_gpio_irq_per_core: an IO_BANK0 edge interrupt on each core. Core 0 handles the edges of one pin, core 1 those of
// another, both through the io_bank0 vector of their own NVIC; core 0 toggles the two pins and judges who saw what.
// One `GPIOCORE|CHECK|...|ok` line per check, then `GPIOCORE|DONE|ok=..|fail=..`, every two seconds.
//
// What it shows
//   - Kvasir::Io::GpioPinIrq<&f, Edge::both, Pin> in core 0's list and GpioPinIrqOn<1, &g, Edge::both, Pin> in a
//     SecondaryCore's: both cores install the io_bank0 vector, each enables its pin in its own PROCn_INTE and reads its
//     own PROCn_INTS. The chip lists io_bank0/io_qspi as per-core lines (InterruptOffsetTraits::perCore), so Startup
//     takes the vector in both tables: "there is one GPIO interrupt per bank, per core. These are completely
//     independent" (RP2040 datasheet 2.3.2; RP2350 the same). Until 2026-10-21 the RP2040's traits had no perCore list
//     and this list did not build there ("installed in both vector tables").
//   - the two cores' handlers stay apart: core 1 never sees an edge of core 0's pin and the other way round, also
//     when both pins change in one write
//   - an output pad's input still sees its own level, so the edges need no wiring
#include "Board.hpp"

#include <atomic>
#include <chip/rp_common/GpioIrq.hpp>
#include <chip/rp_common/Sio.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::TimerClock;

using PinA = HW::Pin::pio_out0;   // core 0's
using PinB = HW::Pin::pio_out1;   // core 1's

namespace HW {
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutput(Pin::led{}), makeOutput(PinA{}), makeOutput(PinB{}));
};
}   // namespace HW

namespace {
// One writer each (its core's handler: a load and a store, no read-modify-write the M0+ would run under the
// cross-core lock), read by core 0's loop.
std::atomic<std::uint32_t> edgesA{0};
std::atomic<std::uint32_t> edgesB{0};
// Handlers that ran on the other core than their entry's: both cores may add, so a fetch_add.
std::atomic<std::uint32_t> wrongCore{0};

void countOn(std::atomic<std::uint32_t>& edges,
             unsigned                    core) {
    edges.store(edges.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    if(Kvasir::Sio::cpuId() != core) { wrongCore.fetch_add(1, std::memory_order_relaxed); }
}
}   // namespace

namespace Edges {
// Run in interrupt context, one call per edge (Edge::both), each on its entry's core.
void onA();
void onB();

void onA() { countOn(edgesA, 0); }

[[KVASIR_CORE1_CODE]] void onB() { countOn(edgesB, 1); }
}   // namespace Edges

using IrqA = Kvasir::Io::GpioPinIrq<&Edges::onA, Kvasir::Io::Edge::both, PinA>;
using IrqB = Kvasir::Io::GpioPinIrqOn<1, &Edges::onB, Kvasir::Io::Edge::both, PinB>;

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main();

using Core1 = Kvasir::Startup::
  SecondaryCore<&core1Main, Kvasir::Startup::LaunchTimeout<Clock, 2000>, Core1FaultHandler, IrqB>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         IrqA,
                                         Core1>;

[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main() {
    while(true) { asm volatile("wfi"); }
}

namespace {
constexpr std::uint32_t toggles = 64;
constexpr auto          settle  = 2ms;   // far beyond an interrupt's latency, at any optimisation

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("GPIOCORE|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("GPIOCORE|CHECK|{}|FAIL", what);
    }
}

// Waits (bounded) until `edges` has grown by one past `before`.
bool waitForEdge(std::atomic<std::uint32_t> const& edges,
                 std::uint32_t                     before) {
    auto const deadline = Clock::now() + settle;
    while(edges.load(std::memory_order_relaxed) == before) {
        if(Clock::now() > deadline) { return false; }
    }
    return true;
}

void waitSettle() {
    auto const until = Clock::now() + settle;
    while(Clock::now() < until) {}
}

struct Counts {
    std::uint32_t a;
    std::uint32_t b;
};

Counts counts() {
    return {edgesA.load(std::memory_order_relaxed), edgesB.load(std::memory_order_relaxed)};
}

// Toggles the pin(s) `Toggles` times, each after the last edge was taken, and returns the growth of both counters.
template<typename... Pins>
Counts run(std::atomic<std::uint32_t> const& waitOn) {
    auto const start = counts();
    for(std::uint32_t i = 0; i < toggles; ++i) {
        auto const before = waitOn.load(std::memory_order_relaxed);
        apply(toggle(Pins{})...);   // one apply: both pins change in one write when there are two
        if(!waitForEdge(waitOn, before)) { break; }
    }
    waitSettle();
    auto const end = counts();
    return {end.a - start.a, end.b - start.b};
}

void round(std::uint32_t n) {
    ok   = 0;
    fail = 0;

    auto const onlyA = run<PinA>(edgesA);
    UC_LOG_I("GPIOCORE|A only|core 0 {} edges, core 1 {} edges", onlyA.a, onlyA.b);
    judge(onlyA.a == toggles, "core 0 takes every edge of its pin");
    judge(onlyA.b == 0, "core 1 sees none of them");

    auto const onlyB = run<PinB>(edgesB);
    UC_LOG_I("GPIOCORE|B only|core 0 {} edges, core 1 {} edges", onlyB.a, onlyB.b);
    judge(onlyB.b == toggles, "core 1 takes every edge of its pin");
    judge(onlyB.a == 0, "core 0 sees none of them");

    auto const both = run<PinA, PinB>(edgesB);
    UC_LOG_I("GPIOCORE|both|core 0 {} edges, core 1 {} edges", both.a, both.b);
    judge(both.a == toggles && both.b == toggles, "both pins in one write: each core its own edge");

    judge(wrongCore.load(std::memory_order_relaxed) == 0, "every handler ran on its own core");

    UC_LOG_I("GPIOCORE|DONE|round={}|ok={}|fail={}", n, ok, fail);
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "179_gpio_irq_per_core: GPIO{} on core 0's io_bank0, GPIO{} on core 1's, core 1 running: {}",
      Kvasir::Io::pinNumber(PinA{}),
      Kvasir::Io::pinNumber(PinB{}),
      Core1::running());

    std::uint32_t n    = 0;
    auto          next = Clock::now();
    while(true) {
        if(Clock::now() >= next) {
            round(++n);
            apply(toggle(HW::Pin::led{}));
            next = Clock::now() + 2s;
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
