// 118_static_function_publish: a callback slot an interrupt calls, replaced by thread code while the interrupt
// keeps coming - the way a driver's completion callback is (DMA, ADC, PIO, UART). A timer alarm fires every few
// microseconds and calls the slot; the main loop replaces the slot with a callback of the same type that
// captures four words belonging together. Once by plain assignment of a StaticFunction, once by publish().
// Judges itself: one line per phase, then PUBLISH|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::StaticFunction<R(Args...), Size>::publish(f) (kvasir/Util/StaticFunction.hpp): the invoker is
//     cleared, the captures written, the new invoker stored last - an interrupt in between sees the old
//     callback, none, or the new one, never half of each; a slot found empty is a call that does not happen
//   - `slot = callable` goes through publish() too; copy and move assignment of a StaticFunction stay trivial
//     (queues of requests need a trivially copyable type) and are NOT safe against a live interrupt: the plain
//     phase shows why - the same invoker over captures half old, half new
//   - operator() reads the invoker first and calls a copy of the captures, so a callback replaced (or
//     replacing itself) while it runs keeps its own captures to the end
//   - what a call costs: cycles and stack per call for a small callback in a 4-, 16- and 128-byte slot, and for
//     callbacks that fill the slot - the copy is the callback's own size, not the slot's (COST lines)
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/LoopProfiler.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/StaticFunction.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock   = HW::TimerClock;
using Systick = HW::SystickClock;

namespace Isr { void onTick(); }   // namespace Isr

using TickAlarm = Kvasir::Timer::Alarm<Clock, 0, &Isr::onTick>;

template<typename... CycleCounter>
using StartupWith = Kvasir::Startup::Startup<HW::ClockSettings,
                                             Clock,
                                             Systick,
                                             HW::ComBackend,
                                             Kvasir::Boot::Report<>,
                                             FaultHandler,
                                             StackProtector,
                                             HW::LedPinConfig,
                                             CycleCounter...,
                                             TickAlarm>;

// core cycles: SysTick runs on the processor clock on the RP2040; the M33 has the DWT counter, a Startup entry that
// switches it on
#ifdef KVASIR_CHIP_RP2040
using Cycles  = Kvasir::Profile::SystickCycles<Systick>;
using Startup = StartupWith<>;
#else
using Cycles  = Kvasir::Profile::DwtCyclesAt<HW::clockSpeedValue>;
using Startup = StartupWith<Cycles>;
#endif

namespace {
// As fast as the alarm can sensibly go: the interrupt itself takes a few hundred cycles.
constexpr auto tickPeriod = 3us;
constexpr auto phaseTime  = 1s;

// Four words that belong together, as a buffer pointer, a length, a channel and a cookie would.
struct Words {
    std::uint32_t a;
    std::uint32_t b;
    std::uint32_t c;
    std::uint32_t d;
};

constexpr Words wordsFor(std::uint32_t n) { return {n, ~n, n + 1U, n ^ 0xA5A5'A5A5U}; }

constexpr bool consistent(Words const& w) {
    return w.b == ~w.a && w.c == w.a + 1U && w.d == (w.a ^ 0xA5A5'A5A5U);
}

using Slot = Kvasir::StaticFunction<void(), sizeof(Words)>;

// What the interrupt saw: calls, calls whose captures did not belong together, ticks that found the slot
// empty. Only the interrupt writes them while a phase runs.
std::atomic<std::uint32_t> calls{0};
std::atomic<std::uint32_t> torn{0};
std::atomic<std::uint32_t> empty{0};
std::atomic<std::uint32_t> ticks{0};
std::atomic<bool>          running{false};

Slot slot{};

void checkCall(Words const& w) {
    calls.fetch_add(1, std::memory_order_relaxed);
    if(!consistent(w)) { torn.fetch_add(1, std::memory_order_relaxed); }
}

Slot callbackFor(std::uint32_t n) {
    return Slot{[w = wordsFor(n)]() { checkCall(w); }};
}

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool good) { (good ? ok : fail) += 1; }

std::string_view verdict(bool good) {
    return good ? std::string_view{"ok"} : std::string_view{"MISMATCH"};
}

struct Phase {
    std::uint32_t replaced;
    std::uint32_t ticks;
    std::uint32_t calls;
    std::uint32_t torn;
    std::uint32_t empty;
};

template<typename Replace>
Phase runPhase(Replace replace) {
    slot = callbackFor(0);   // before the interrupt runs: no race yet
    calls.store(0, std::memory_order_relaxed);
    torn.store(0, std::memory_order_relaxed);
    empty.store(0, std::memory_order_relaxed);
    ticks.store(0, std::memory_order_relaxed);
    running.store(true, std::memory_order_relaxed);
    TickAlarm::armIn(tickPeriod);

    std::uint32_t n   = 0;
    auto const    end = Clock::now() + phaseTime;
    while(Clock::now() < end) {
        for(int i = 0; i < 64; ++i) { replace(++n); }
    }

    running.store(false, std::memory_order_relaxed);
    Clock::delay(10 * tickPeriod);   // the last tick has run
    return {n,
            ticks.load(std::memory_order_relaxed),
            calls.load(std::memory_order_relaxed),
            torn.load(std::memory_order_relaxed),
            empty.load(std::memory_order_relaxed)};
}

// --- What one call costs ---------------------------------------------------------------------------------
// A slot at namespace scope, filled once: the call cannot be resolved at compile time, as in a driver.
template<std::size_t SlotSize, std::size_t CaptureSize>
Kvasir::StaticFunction<void(), SlotSize> costSlot{};

std::uint32_t  costSink{};
std::uintptr_t deepestSp{};

[[gnu::always_inline]] inline std::uintptr_t stackPointer() {
    std::uintptr_t sp{};
    asm volatile("mov %0, sp" : "=r"(sp));
    return sp;
}

constexpr std::uint32_t callsPerRun = 1000;
constexpr int           runs        = 5;

struct Cost {
    std::uint32_t cyclesPerCall;
    std::uint32_t stackBytes;   // from the caller of callOnce() to the callback's body
};

// One call in a frame of its own, as an interrupt handler that calls a slot is: the stack measured from its
// caller is that frame (with the copy the call makes) and the invoker's.
template<std::size_t SlotSize>
[[gnu::noinline]] void callOnce(Kvasir::StaticFunction<void(),
                                                       SlotSize> const& fn) {
    fn();
}

template<std::size_t SlotSize,
         std::size_t CaptureSize>
[[gnu::noinline]] Cost measureCost() {
    std::array<std::uint32_t, CaptureSize / 4> words{};
    for(std::uint32_t i = 0; i < words.size(); ++i) { words[i] = i + 1U; }
    costSlot<SlotSize, CaptureSize> = [words]() {
        costSink += words.front() + words.back();
        deepestSp = stackPointer();
    };

    // the compiler forgets which function the slot holds: it must call through the invoker, as a driver does
    auto const* slotPtr = &costSlot<SlotSize, CaptureSize>;
    asm volatile("" : "+r"(slotPtr));
    auto const& fn = *slotPtr;

    std::uintptr_t const top = stackPointer();
    callOnce(fn);
    auto const stackBytes = static_cast<std::uint32_t>(top - deepestSp);

    std::uint32_t best{~0U};
    for(int run = 0; run < runs; ++run) {   // the fastest run: one without an interrupt in it
        auto const t0 = Cycles::now();
        for(std::uint32_t i = 0; i < callsPerRun; ++i) { fn(); }
        best = std::min(best, Cycles::now() - t0);
    }
    return {(best + callsPerRun / 2) / callsPerRun, stackBytes};
}

template<std::size_t SlotSize,
         std::size_t CaptureSize>
Cost logCost() {
    auto const c = measureCost<SlotSize, CaptureSize>();
    UC_LOG_I("PUBLISH|COST|slot {} B|callback {} B|{} cycles per call|{} B stack per call",
             SlotSize,
             CaptureSize,
             c.cyclesPerCall,
             c.stackBytes);
    return c;
}

void logPhase(std::string_view name,
              Phase const&     p,
              bool             good) {
    UC_LOG_I("PUBLISH|{}|replaced {} times|{} ticks|{} calls|{} torn|{} found empty|{}",
             name,
             p.replaced,
             p.ticks,
             p.calls,
             p.torn,
             p.empty,
             verdict(good));
}
}   // namespace

namespace Isr {
void onTick() {
    ticks.fetch_add(1, std::memory_order_relaxed);
    if(slot) {
        slot();
    } else {
        empty.fetch_add(1, std::memory_order_relaxed);
    }
    if(running.load(std::memory_order_relaxed)) { TickAlarm::armIn(tickPeriod); }
}
}   // namespace Isr

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "118_static_function_publish: a {}-byte callback slot called every {} by a timer alarm, "
      "replaced from the main loop for {} per phase",
      sizeof(Words),
      tickPeriod,
      phaseTime);

    // 1. Plain assignment: the trivial move of the whole object. The invoker never changes (every callback
    //    is the same lambda type), so an interrupt between two of the capture words calls a whole function
    //    over half-written captures. Not judged as a failure of anything: it is what publish() is for.
    auto const plain = runPhase([](std::uint32_t n) { slot = callbackFor(n); });
    logPhase("PLAIN", plain, true);

    // 2. publish(): the interrupt sees the old callback, none, or the new one.
    auto const published   = runPhase([](std::uint32_t n) { slot.publish(callbackFor(n)); });
    bool const publishGood = published.torn == 0 && published.calls > 0
                          && published.calls + published.empty == published.ticks;
    judge(publishGood);
    logPhase("PUBLISH", published, publishGood);

    // 3. `slot = lambda` is publish() as well.
    auto const assigned
      = runPhase([](std::uint32_t n) { slot = [w = wordsFor(n)]() { checkCall(w); }; });
    bool const assignGood = assigned.torn == 0 && assigned.calls > 0;
    judge(assignGood);
    logPhase("ASSIGN_CALLABLE", assigned, assignGood);

    // 4. What a call costs. A 4-byte callback costs the same in a 128-byte slot as in a 4-byte one: the call
    //    copies the callback (its captures), not the whole slot.
    auto const small = logCost<4, 4>();
    logCost<16, 4>();
    logCost<16, 16>();
    auto const smallBig = logCost<128, 4>();
    logCost<128, 128>();
    bool const costGood = smallBig.stackBytes <= small.stackBytes + 8;
    judge(costGood);
    UC_LOG_I("PUBLISH|COST|4-byte callback: {} B stack in a 128-byte slot, {} B in a 4-byte one|{}",
             smallBig.stackBytes,
             small.stackBytes,
             verdict(costGood));

    UC_LOG_I("PUBLISH|DONE|ok={}|fail={}|plain assignment tore {} of {} calls",
             ok,
             fail,
             plain.torn,
             plain.calls);

    HW::Every<Systick> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
