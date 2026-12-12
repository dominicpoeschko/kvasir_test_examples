// 145_trace_ring: a Kvasir::Trace::Ring recorded from an interrupt. TIMER0's alarm 0 fires every millisecond and
// records one record per firing - its comparator time, its number and the LED level - into a 64-record ring. Once
// the ring has wrapped, the loop stops the recording, reads the ring back with forEach() and judges it, then lets the
// interrupt record on for the outside view: TRACE|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Trace::Ring<"edges", 64, "us", "n", "level"> (kvasir/Util/Trace.hpp): record() from an interrupt is
//     three stores and a count, no log line, so it does not move the timing it traces
//   - forEach() gives the kept records oldest first, also after the wrap; count() is the records ever written, not
//     the kept ones; clear() starts over
//   - the ring describes itself (a constant descriptor with the layout string "edges:us,n,level"), so
//     `kvasir_bench.py trace` and the printer's Inspect tab read it from a running core by its symbol
//   - one writer: forEach() runs while the interrupt does not record (a flag it checks), as Trace.hpp asks
#include "Board.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Trace.hpp>
#include <string_view>

using namespace std::chrono_literals;

// TIMER0 is the alarm's counter; SysTick stays in the list for the log timestamps.
using Clock   = HW::TimerClock;
using Systick = HW::SystickClock;

namespace Alarms { void onTick(); }   // namespace Alarms

using TickAlarm = Kvasir::Timer::Alarm<Clock, 0, &Alarms::onTick>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Systick,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         TickAlarm>;

using Edges = Kvasir::Trace::Ring<"edges", 64, "us", "n", "level">;

namespace {
constexpr auto          tickPeriod = 1ms;
constexpr std::uint32_t capacity   = 64;
// the loop stops the recording after this many records: past the first wrap
constexpr std::uint32_t stopAfter = capacity + 36;

Clock::time_point          nextTick{};   // the handler's own after the first arm
std::uint32_t              tickNumber = 0;
bool                       level      = false;
std::atomic<bool>          recording{true};
std::atomic<std::uint32_t> recorded{0};

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("TRACE|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

namespace Alarms {
void onTick() {
    // the comparator time of this firing, in us (the low word of TIMER0)
    auto const us = static_cast<std::uint32_t>(nextTick.time_since_epoch().count());
    ++tickNumber;
    if(tickNumber % 8 == 0) {
        level = !level;
        apply(toggle(HW::Pin::led{}));
    }
    if(recording.load(std::memory_order_relaxed)) {
        Edges::record(us, tickNumber, level);
        recorded.store(recorded.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    }
    nextTick += tickPeriod;
    TickAlarm::arm(nextTick);
}
}   // namespace Alarms

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "145_trace_ring: TIMER0 alarm 0 every {}, one record per firing into a {}-record Trace::Ring",
      tickPeriod,
      capacity);

    Edges::clear();
    nextTick = Clock::now() + tickPeriod;
    TickAlarm::arm(nextTick);

    while(recorded.load(std::memory_order_relaxed) < stopAfter) {
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
    recording.store(false, std::memory_order_relaxed);
    // a firing that read `recording` just before the store may still be inside record(): one period is enough
    auto const settle = Clock::now() + 2 * tickPeriod;
    while(Clock::now() < settle) {}

    auto const written = Edges::count();
    judge(written == recorded.load(std::memory_order_relaxed), "count = records written");

    std::uint32_t kept     = 0;
    std::uint32_t firstN   = 0;
    std::uint32_t previous = 0;
    bool          inOrder  = true;
    bool          spacing  = true;
    std::uint32_t prevUs   = 0;
    Edges::forEach([&](Edges::Record const& r) {
        if(kept == 0) {
            firstN = r[1];
        } else {
            inOrder = inOrder && r[1] == previous + 1;
            spacing = spacing && r[0] - prevUs == 1000;
        }
        previous = r[1];
        prevUs   = r[0];
        ++kept;
    });
    judge(kept == capacity, "the ring keeps its capacity after the wrap");
    judge(inOrder && previous - firstN + 1 == kept, "oldest first after the wrap");
    judge(spacing, "records 1 ms apart (comparator times)");
    judge(previous == firstN + capacity - 1 && written >= capacity,
          "the newest record is the last one written");

    // the last records as the loop reads them, for comparison with `kvasir_bench.py trace ... --last 4`
    std::uint32_t index = 0;
    Edges::forEach([&](Edges::Record const& r) {
        if(index++ >= capacity - 4) { UC_LOG_I("TRACE|ROW|us={}|n={}|level={}", r[0], r[1], r[2]); }
    });

    Edges::clear();
    std::uint32_t afterClear = 0;
    Edges::forEach([&](Edges::Record const&) { ++afterClear; });
    judge(Edges::count() == 0 && afterClear == 0, "clear() empties the ring");

    UC_LOG_I("TRACE|DONE|ok={}|fail={}", ok, fail);

    // record on, for the outside view (kvasir_bench.py trace / the printer's Inspect tab)
    recording.store(true, std::memory_order_relaxed);
    // asm volatile: a side effect, or the loop may be assumed to end - and its only exit is the guard's panic
    while(true) {
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
        asm volatile("" ::: "memory");
    }
}

template struct Kvasir::Startup::Start<Startup>;
