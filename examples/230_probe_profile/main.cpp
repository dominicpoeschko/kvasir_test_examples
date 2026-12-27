// 230_probe_profile: an image whose time goes where it says, for a profile taken from outside - the debug probe samples
// the core's program counter (DWT_PCSR) while it runs (`kvasir_bench.py profile`, the printer's `sample`; a Kvasir
// probe samples by itself, a J-Link read by read). Every frame of `framePeriod` the image spends a known share in
// `ProfileHot::spin()`, a smaller one in `ProfileWarm::spin()` and waits out the rest; it measures those shares itself
// and logs them, so host/check_profile.py can hold the profile against them.
//
// What it shows
//   - a profile through the probe: which function the core spends its time in, without a line of instrumentation in
//     it - the image's own measurement is only the answer key
//   - the self measurement: each part of a frame timed by the core's cycle clock (HW::SystickClock), summed over
//     `reportEvery`, `PROFILE|SHARE|...` with the shares in permille
//   - PROFILE|DONE|ok=..|fail=..: the shares came out as the frame plans them (hot `hotPermille`, warm
//     `warmPermille`, each within `tolerancePermille`), then a SHARE line every `reportEvery` for as long as it runs
//   - a wait done by the probe: `ProfileReport::count` goes up with every SHARE line, and `kvasir_bench.py peek
//     ... --until changed` answers when it did. A Kvasir probe looks at the word by itself, with every pass of its loop;
//     nothing in the image knows of the wait. host/check_wait.py holds two such moments against `reportEvery`
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace ProfileReport {
// how many SHARE lines this boot has written: what a wait on the probe watches (README "Running it")
[[gnu::used]] inline std::uint32_t volatile count = 0;
}   // namespace ProfileReport

namespace {
constexpr std::chrono::microseconds framePeriod{10'000};
constexpr std::uint32_t             hotPermille       = 700;
constexpr std::uint32_t             warmPermille      = 200;
constexpr std::uint32_t             tolerancePermille = 30;
constexpr std::chrono::seconds      reportEvery{5};
static_assert(hotPermille + warmPermille + 2 * tolerancePermille < 1000,
              "the frame keeps some time for the wait: a frame that overruns is no frame");

constexpr auto hotTime  = framePeriod * hotPermille / 1000;
constexpr auto warmTime = framePeriod * warmPermille / 1000;

// A part of the frame: arithmetic the compiler cannot drop (the result goes to a volatile), in a function of its own
// that nothing inlines - its samples land in its own body, under its own name. Each spins until its time is over and
// looks at the clock once every `stepsPerLook` steps (~5 us): the clock read is a function of its own in the sanitize
// build, and looked at every 64 steps it took 15 % of the frame away from the spins on the first board run.
constexpr unsigned stepsPerLook = 1024;
std::uint32_t volatile sink;

struct ProfileHot {
    [[gnu::noinline]] static void spin(Clock::time_point until) {
        std::uint32_t x = sink | 1U;
        while(Clock::now() < until) {
            for(unsigned i = 0; i != stepsPerLook; ++i) {
                x ^= x << 13U;
                x ^= x >> 17U;
                x ^= x << 5U;
            }
        }
        sink = x;
    }
};

struct ProfileWarm {
    [[gnu::noinline]] static void spin(Clock::time_point until) {
        std::uint32_t x = sink + 7U;
        while(Clock::now() < until) {
            for(unsigned i = 0; i != stepsPerLook; ++i) { x = (x * 1'664'525U) + 1'013'904'223U; }
        }
        sink = x;
    }
};

std::uint32_t permille(Clock::duration part,
                       Clock::duration whole) {
    return static_cast<std::uint32_t>((part.count() * 1000) / whole.count());
}

bool near(std::uint32_t measured,
          std::uint32_t planned) {
    return measured + tolerancePermille >= planned && measured <= planned + tolerancePermille;
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I("PROFILE|START|frame {}|hot {}|warm {}|the rest waits",
             framePeriod,
             hotTime,
             warmTime);

    Clock::duration hot{};
    Clock::duration warm{};
    Clock::duration all{};
    bool            judged = false;

    HW::Every<Clock> frame{framePeriod, Clock::now()};
    HW::Every<Clock> report{reportEvery, Clock::now() + reportEvery};
    while(true) {
        Startup::run<Kvasir::Hook::MainLoop>();   // in the frame's waiting part
        while(!frame.due()) {}
        auto const begin = frame.next() - frame.period();
        ProfileHot::spin(begin + hotTime);
        auto const hotEnd = Clock::now();
        ProfileWarm::spin(hotEnd + warmTime);
        auto const warmEnd = Clock::now();
        hot += hotEnd - begin;
        warm += warmEnd - hotEnd;
        all += framePeriod;

        if(report.due()) {
            std::uint32_t const hotShare  = permille(hot, all);
            std::uint32_t const warmShare = permille(warm, all);
            UC_LOG_I(
              "PROFILE|SHARE|ProfileHot::spin {} permille|ProfileWarm::spin {} permille|waiting {} "
              "permille",
              hotShare,
              warmShare,
              1000U - hotShare - warmShare);
            ProfileReport::count = ProfileReport::count + 1;
            if(!judged) {
                judged                = true;
                bool const     hotOk  = near(hotShare, hotPermille);
                bool const     warmOk = near(warmShare, warmPermille);
                unsigned const ok     = (hotOk ? 1U : 0U) + (warmOk ? 1U : 0U);
                if(!hotOk) {
                    UC_LOG_E("PROFILE|FAIL|hot {} permille, planned {}", hotShare, hotPermille);
                }
                if(!warmOk) {
                    UC_LOG_E("PROFILE|FAIL|warm {} permille, planned {}", warmShare, warmPermille);
                }
                UC_LOG_I("PROFILE|DONE|ok={}|fail={}", ok, 2U - ok);
            }
            hot  = {};
            warm = {};
            all  = {};
            frame.skipTo(Clock::now());   // the report's own time belongs to no frame
        }
    }
}

template struct Kvasir::Startup::Start<Startup>;
