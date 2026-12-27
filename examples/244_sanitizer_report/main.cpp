// 244_sanitizer_report: undefined behaviour met in a `sanitize` image: a line in the log and a count, and the program
// goes on. Three steps do on purpose what the standard leaves undefined; each has to be reported once, and the image
// judges that itself. README.md has the commands and the log.
//
// What it shows
//   - the sanitize variant's report (kvasir/Runtime/ubsan.hpp): `UB: <kind> at <address>` as an error line, the
//     address behind the check in the function that did it
//   - Kvasir::Ubsan::ubsanReports: how many since boot and where the last one was, a word pair in RAM that outlives a
//     lost log line - `kvasir_bench.py ub` reads it over the debug probe, exit 3 when it is not 0
//   - a report is not the end: the run goes on, with a value nobody may rely on. The two kinds that cannot go on (an
//     unreachable place reached, a function left without its return value) panic instead: 80_panic_reboot, step 7
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <limits>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

#ifdef __has_feature
    #if __has_feature(undefined_behavior_sanitizer)
        #define EXAMPLE_HAS_UBSAN 1
    #endif
#endif

namespace {
// Without the sanitizer nothing checks the steps, and what they do is undefined: no other variant runs them.
#ifdef EXAMPLE_HAS_UBSAN
constexpr bool sanitized = true;
#else
constexpr bool sanitized = false;
#endif

// not constants to the compiler, so every step is met at run time
std::uint32_t volatile distance = 40;
std::int32_t volatile full      = std::numeric_limits<std::int32_t>::max();
std::int32_t volatile lowest    = std::numeric_limits<std::int32_t>::min();

// where the results go: nobody looks at them
std::uint32_t volatile unsignedSink;
std::int32_t volatile signedSink;

// never inlined: the report's address is in the function that did it
[[gnu::noinline]] void shiftTooFar() { unsignedSink = 1U << distance; }

[[gnu::noinline]] void addPastTheEnd() { signedSink = full + 1; }

[[gnu::noinline]] void negateTheLowest() { signedSink = -lowest; }

struct Step {
    std::string_view what;
    void (*run)();
};

constexpr std::array steps{
  Step{"1U shifted by 40",     shiftTooFar},
  Step{   "INT32_MAX + 1",   addPastTheEnd},
  Step{      "-INT32_MIN", negateTheLowest},
};
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    std::uint32_t ok   = 0;
    std::uint32_t fail = 0;
    if constexpr(sanitized) {
        for(auto const& step : steps) {
            std::uint32_t const before = Kvasir::Ubsan::ubsanReports.count;
            step.run();
            std::uint32_t const reports = Kvasir::Ubsan::ubsanReports.count - before;
            if(reports == 1) {
                ++ok;
                UC_LOG_I("UBREPORT|STEP|{}|reported once, went on", step.what);
            } else {
                ++fail;
                UC_LOG_E("UBREPORT|FAIL|{}|{} reports, one expected", step.what, reports);
            }
        }
    } else {
        UC_LOG_W("UBREPORT|SKIP|no sanitizer in this variant: flash 244_sanitizer_report_sanitize");
    }
    UC_LOG_I("UBREPORT|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
