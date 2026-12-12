// 214_systick_short_interval: Clock::ShortInterval (core_cortex_common Systick.hpp) - short intervals on the SysTick
// counter alone, one register read, against now()'s pairing of the counter with its overrun word. Every number is
// taken against the chip's own 1 MHz TIMER (HW::TimerClock), a second clock. Judges itself: SHORT|DONE|ok=..|fail=..
//
// What it shows
//   - stamp() / since(stamp): what one read costs, against Clock::now() (each over 1000 reads)
//   - wait(d) from 10 us to 50 ms: as long as asked, within the TIMER's microsecond
//   - since() over an interval that crosses the counter's reload (the counter goes 0 -> 2^24 - 1): still right
//   - wait() longer than one reload (2^24 ticks: 112 ms at 150 MHz, 134 ms at 125 MHz) is Clock::delay(): right too
//   - what it is for: microsecond work in a busy loop - kvasir_devices OneWire's checked slots take it as their
//     SlotTimer by default when the bus's Clock has one
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::TimerClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using Short = Clock::ShortInterval;
using Us    = std::chrono::microseconds;
using Ns    = std::chrono::nanoseconds;

int ok{};
int fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("SHORT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

/// The TIMER's microseconds since `t0`.
Us timerSince(HW::TimerClock::time_point t0) {
    return std::chrono::duration_cast<Us>(HW::TimerClock::now() - t0);
}

/// Each read's cost over 1000 of them, on the TIMER (the reads' results summed so none is dropped).
template<typename Read>
Ns perRead(Read&& read) {
    std::uint64_t sink{};
    auto const    t0 = HW::TimerClock::now();
    for(int i = 0; i < 1000; ++i) { sink += read(); }
    auto const took = HW::TimerClock::now() - t0;
    asm volatile("" : : "r"(sink));
    return std::chrono::duration_cast<Ns>(took) / 1000;
}

/// |a - b| <= tolerance.
bool near(Us a,
          Us b,
          Us tolerance) {
    return (a > b ? a - b : b - a) <= tolerance;
}

void readCost() {
    auto const now
      = perRead([] { return static_cast<std::uint64_t>(Clock::now().time_since_epoch().count()); });
    auto const stamp = perRead([] { return std::uint64_t{Short::stamp().count}; });
    auto const s0    = Short::stamp();
    auto const since
      = perRead([s0] { return static_cast<std::uint64_t>(Short::since(s0).count()); });
    UC_LOG_I("SHORT|read cost|now() {} ns|stamp() {} ns|since() {} ns",
             now.count(),
             stamp.count(),
             since.count());
    judge(stamp < now && since < now, "stamp() and since() cheaper than now()");
}

void waits() {
    constexpr std::array<Us, 5> asked{Us{10}, Us{100}, Us{1'000}, Us{10'000}, Us{50'000}};
    bool                        good = true;
    // once before measuring: the first call of wait() and the TIMER's now() run from flash (XIP) through the cache's
    // misses - 3 us more for the first 10 us on an RP2350 (2026-11-07)
    Short::wait(Us{10});
    static_cast<void>(timerSince(HW::TimerClock::now()));
    for(auto const d : asked) {
        auto const t0 = HW::TimerClock::now();
        Short::wait(d);
        auto const took = timerSince(t0);
        UC_LOG_I("SHORT|wait|{} asked|{} on the TIMER", d, took);
        good = good && took >= d - Us{1} && near(took, d, Us{2} + d / 1'000);
    }
    judge(good, "wait(10 us .. 50 ms): as long as asked, within 1 us + 0.1 %");
}

void acrossTheReload() {
    // the counter counts down: wait for it just above 0, so the next interval crosses its reload
    constexpr std::uint32_t justAbove = 2'000;
    while(Short::stamp().count > justAbove) {}
    auto const t0    = HW::TimerClock::now();
    auto const start = Short::stamp();
    Clock::delay(1ms);
    auto const since = std::chrono::duration_cast<Us>(Short::since(start));
    auto const timer = timerSince(t0);
    UC_LOG_I("SHORT|across the reload|since() {}|TIMER {}", since, timer);
    judge(near(since, timer, Us{2}), "since() across the counter's reload");
}

void longerThanAReload() {
    constexpr auto d  = 200ms;   // more than one reload at any clock these boards run
    auto const     t0 = HW::TimerClock::now();
    Short::wait(d);
    auto const took = timerSince(t0);
    UC_LOG_I("SHORT|wait past a reload|{} asked|{} on the TIMER",
             std::chrono::duration_cast<Us>(d),
             took);
    judge(near(took, d, Us{200}), "wait() longer than a reload is delay(): as long as asked");
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("214_systick_short_interval: SysTick at {} Hz, one reload {} ticks",
             HW::clockSpeedValue,
             std::uint32_t{1U << 24U});
    readCost();
    waits();
    acrossTheReload();
    longerThanAReload();
    UC_LOG_I("SHORT|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
