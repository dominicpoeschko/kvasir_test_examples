// 141_periodic_32bit: the 8-byte timers and a period changed at run time (kvasir/Util/Periodic.hpp). An Every and an
// Every32 change their period between two firings, measured on the core clock; a Deadline32 is armed, read, fired
// once, restarted, read past its end and stopped. Judges itself: PERIODIC|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Every32<Clock> and Kvasir::Deadline32<Clock>: 8 bytes each (static_assert), counting in the clock's
//     ShortTick (~1 us) in 32 bits, where Every / Deadline keep a 64-bit time_point
//   - Every::setPeriod / Every32::setPeriod: the new period counts from the last grid point - a shorter one fires
//     its period after the last due(), a longer one never early (measured: due() to due() across each switch)
//   - Deadline32: restart(), remaining() (signed: positive while armed, negative once expired, zero when stopped),
//     due() true exactly once, stop() / isStopped()
//   - the 2^32-unit wrap (about 71 min in ShortTicks at 150 MHz) is not waited for here: the SDK host test
//     tests/util_periodic_tests.cpp drives it on a fake clock
#include "Board.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

static_assert(sizeof(Kvasir::Every32<Clock>) == 8,
              "Every32 is two 32-bit words");
static_assert(sizeof(Kvasir::Deadline32<Clock>) == 8,
              "Deadline32 is two 32-bit words");
static_assert(sizeof(Kvasir::Every<Clock>) == 16,
              "Every keeps a 64-bit period and a 64-bit time_point");

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

using Us = std::chrono::duration<std::int64_t, std::micro>;

// a firing is polled in a tight loop, so it is seen within a few us of its due time; the 32-bit forms also round
// the period to a whole ShortTick (below 1 us)
constexpr Us early = Us{2};
constexpr Us late  = Us{200};

void judge(bool             good,
           std::string_view what,
           Us               got,
           Us               want) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("PERIODIC|CHECK|{}|{} us, wanted {} us|{}",
             what,
             got.count(),
             want.count(),
             std::string_view{good ? "ok" : "FAIL"});
}

void judgeGap(std::string_view what,
              Us               got,
              Us               want) {
    judge(got >= want - early && got <= want + late, what, got, want);
}

// the time of the next due() of t, polled
template<typename T>
Clock::time_point waitDue(T& t) {
    while(true) {
        auto const now = Clock::now();
        if(t.due(now)) { return now; }
    }
}

template<typename T>
void periodSwitch(T&               timer,
                  std::string_view name) {
    // the first due() is at construction, the clock read in the constructor: the grid starts there, so the gap is
    // measured from the second firing on
    (void)waitDue(timer);
    auto const first = waitDue(timer);   // a grid point
    auto const t1    = waitDue(timer);
    judgeGap(name == "Every" ? "Every 100 ms" : "Every32 100 ms",
             std::chrono::duration_cast<Us>(t1 - first),
             Us{100ms});

    // shorter, right after a firing: 40 ms after that firing, not 100
    timer.setPeriod(40ms);
    auto const t2 = waitDue(timer);
    judgeGap(name == "Every" ? "Every shorter: 40 ms after the last due()"
                             : "Every32 shorter: 40 ms after the last due()",
             std::chrono::duration_cast<Us>(t2 - t1),
             Us{40ms});

    // longer, switched 25 ms into a period: 150 ms after the last due(), never early
    auto const midway = t2 + 25ms;
    while(Clock::now() < midway) {}
    timer.setPeriod(150ms);
    auto const t3 = waitDue(timer);
    judgeGap(name == "Every" ? "Every longer, switched midway: 150 ms after the last due()"
                             : "Every32 longer, switched midway: 150 ms after the last due()",
             std::chrono::duration_cast<Us>(t3 - t2),
             Us{150ms});

    // and the grid goes on at the new period
    auto const t4 = waitDue(timer);
    judgeGap(name == "Every" ? "Every then 150 ms" : "Every32 then 150 ms",
             std::chrono::duration_cast<Us>(t4 - t3),
             Us{150ms});
}

template<typename D>
Us us(D d) {
    return std::chrono::duration_cast<Us>(d);
}

void deadline32() {
    Kvasir::Deadline32<Clock> d{};
    judge(d.isStopped() && d.remaining().count() == 0,
          "Deadline32 starts stopped, remaining 0",
          Us{},
          Us{});

    auto const armedAt = Clock::now();
    d.restart(30ms, armedAt);
    auto const left = us(d.remaining(armedAt + 10ms));
    judgeGap("Deadline32 30 ms, 10 ms in: remaining", left, Us{20ms});
    judge(d.armed() && !d.expired(), "Deadline32 armed, not expired", Us{}, Us{});

    auto const fired = waitDue(d);
    judgeGap("Deadline32 due() at its end", us(fired - armedAt), Us{30ms});
    judge(!d.due() && d.isStopped(), "Deadline32 due() only once, then stopped", Us{}, Us{});

    auto const again = Clock::now();
    d.restart(10ms, again);
    auto const past = again + 15ms;
    while(Clock::now() < past) {}
    auto const over = us(d.remaining(past));
    judge(d.expired(past) && over <= -Us{5ms} + late && over >= -Us{5ms} - late,
          "Deadline32 5 ms past its end: remaining negative",
          over,
          -Us{5ms});
    d.stop();
    judge(d.isStopped() && d.remaining().count() == 0 && !d.due(),
          "Deadline32 stop(): stopped, remaining 0, never due",
          Us{},
          Us{});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "141_periodic_32bit: Every / Every32 period switches and a Deadline32 on the core clock ({} "
      "Hz)",
      HW::clockSpeedValue);

    Kvasir::Every<Clock> every{100ms};
    periodSwitch(every, "Every");
    Kvasir::Every32<Clock> every32{100ms};
    periodSwitch(every32, "Every32");
    deadline32();

    UC_LOG_I("PERIODIC|DONE|ok={}|fail={}", ok, fail);

    Kvasir::Every32<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
