// 103_loop_profiler: what each main-loop entry costs (Kvasir::Profile::HookProfiler, kvasir/Runtime/LoopProfiler.hpp).
// Three local drivers and the SDK's StackProtector are on Hook::MainLoop; the image's profiler times every call and
// every turn. After RunFor the device judges the numbers and LoopReport logs the table: LOOPPROF|DONE|ok=..|fail=..
//
// What it shows
//   - the hook Kvasir::Startup::HookProfiler<Tag::User> (Hooks.hpp): one specialisation profiles every run<Hook>()
//   - EntryStats per entry: count, average, worst, busy turns; LoopStats: turns, period, slips over a budget
//   - the time source per core: DWT_CYCCNT on the RP2350's M33, the SysTick clock's low word on the RP2040's M0+
//     (Armv6-M has no cycle counter) - and what one measurement costs on each, calibrated and subtracted
//   - entry names from the function (Fixed::turn), LoopReport's table
#include "Board.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/LoopProfiler.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using namespace std::chrono_literals;

constexpr auto runFor          = 3s;
constexpr auto turnBudgetValue = 1ms;
constexpr auto fixedWork       = 20us;
constexpr auto spikeEvery      = 500ms;
constexpr auto spikeFor        = 3ms;
constexpr auto reportPeriod = 10s;   // longer than the run: the example reports once, after judging

struct LoopProfile {
#ifdef KVASIR_CHIP_RP2040
    using TimeSource = Kvasir::Profile::SystickCycles<HW::SystickClock>;
#else
    using TimeSource = Kvasir::Profile::DwtCyclesAt<HW::clockSpeedValue>;
#endif
    static constexpr auto turnBudget = turnBudgetValue;
};

using Prof = Kvasir::Profile::HookProfiler<LoopProfile>;

template<>
struct Kvasir::Startup::HookProfiler<Kvasir::Tag::User> {
    using type = Prof;
};

namespace {
void waitFor(std::chrono::microseconds d) {
    auto const until = HW::TimerClock::now() + d;
    while(HW::TimerClock::now() < until) {}
}
}   // namespace

struct Empty {
    static void turn() {}

    using Extends = Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &Empty::turn>;
};

struct Fixed {   // a known cost every turn

    static void turn() { waitFor(fixedWork); }

    using Extends = Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &Fixed::turn>;
};

struct Spiky {   // a slip now and then
    static inline Kvasir::Every<HW::TimerClock> every{spikeEvery, HW::TimerClock::time_point{}};

    static void turn() {
        if(every.due()) { waitFor(spikeFor); }
    }

    using Extends = Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &Spiky::turn>;
};

using Report = Kvasir::Profile::LoopReport<LoopProfile, reportPeriod>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         HW::SystickClock,
                                         HW::TimerClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
#ifndef KVASIR_CHIP_RP2040
                                         LoopProfile::TimeSource,   // switches the cycle counter on
#endif
                                         Empty,
                                         Fixed,
                                         Spiky,
                                         Report>;

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("LOOPPROF|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

template<typename E>
Kvasir::Profile::EntryStats const& stats() {
    return Prof::stats<Kvasir::Hook::MainLoop, E>;
}

std::chrono::nanoseconds ns(std::uint64_t ticks) {
    return std::chrono::nanoseconds{static_cast<std::int64_t>(
      ticks * 1'000'000'000ULL / LoopProfile::TimeSource::ticksPerSecond)};
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("103_loop_profiler: 5 entries on MainLoop, turn budget {}, time source {} ({} Hz)",
             turnBudgetValue,
             LoopProfile::TimeSource::name,
             LoopProfile::TimeSource::ticksPerSecond);
    Spiky::every.skipTo(HW::TimerClock::now());
    auto const start = HW::TimerClock::now();
    while(HW::TimerClock::now() - start < runFor) { Startup::run<Kvasir::Hook::MainLoop>(); }

    using Main        = Kvasir::Hook::MainLoop;
    auto const& empty = stats<Kvasir::Startup::Extend<Main, &Empty::turn>>();
    auto const& fixed = stats<Kvasir::Startup::Extend<Main, &Fixed::turn>>();
    auto const& spiky = stats<Kvasir::Startup::Extend<Main, &Spiky::turn>>();
    auto const& loop  = Prof::loop<Main>;
    auto const  avg   = [](auto const& s) { return ns(s.count == 0 ? 0 : s.totalTicks / s.count); };
    UC_LOG_I(
      "LOOPPROF|overhead {} ticks|turns {}|Empty avg {} worst {}|Fixed avg {}|Spiky worst {}|slips "
      "{}",
      Prof::overhead(),
      loop.turns,
      avg(empty),
      ns(empty.worstTicks),
      avg(fixed),
      ns(spiky.worstTicks),
      loop.slips);

    judge(empty.count == loop.turns && fixed.count == loop.turns && spiky.count == loop.turns,
          "every entry ran once a turn");
    judge(avg(empty) < 1us, "an empty entry costs under 1 us after the overhead is subtracted");
    judge(avg(fixed) > fixedWork * 9 / 10 && avg(fixed) < fixedWork * 13 / 10,
          "Fixed's 20 us is measured as such");
    judge(ns(spiky.worstTicks) >= spikeFor && ns(spiky.worstTicks) < spikeFor + 1ms,
          "Spiky's 3 ms is its worst");
    auto const spikes = static_cast<std::uint32_t>(runFor / spikeEvery);
    judge(loop.slips + 1 >= spikes && loop.slips <= spikes + 1,
          "one slip per spike, over the 1 ms budget");
    judge(empty.name == "Empty::turn" && fixed.name == "Fixed::turn" && spiky.name == "Spiky::turn",
          "entry names from the functions");
    Report::report();
    UC_LOG_I("LOOPPROF|DONE|ok={}|fail={}", ok, fail);

    Kvasir::Every<HW::TimerClock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
