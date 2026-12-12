// 02_hello_log: logging with uc_log over RTT, the Kvasir equivalent of pico-examples' hello_world.
//
// There is no printf on the target. UC_LOG_x(fmt, args...) sends the format string's *id* and
// the raw arguments through a SEGGER RTT buffer; the host-side uc_log_printer formats them
// with the string table the build wrote next to the .elf (<target>_string_constants.json).
// A log line therefore costs a few dozen cycles and no flash for the text at all.
//
// What it shows
//   - the six levels, and which ones survive in which build variant
//   - format specifiers: {} for anything, {:#x} / {:#06x} for hex, {:.2f} for floats
//   - logging a std::string_view, a bool, an enum: remote_fmt prints an enum by its
//     enumerator name on the host, so the tick line logs the mood twice on purpose - once
//     as the enum, once through moodName() - to show the two come out the same
//   - the build's git version and the chip's reset cause, the usual first two lines
//   - a rate-limited log for something that happens too often to log every time
//   - a variable that exists only to be logged needs no [[maybe_unused]]: the `release`
//     variant's no-log macro still references its arguments
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cmake_git_version/version.hpp>
#include <kvasir/Log/LogLimited.hpp>
#include <kvasir/Log/RateLimiter.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// The LED is the only pin: common/Board.hpp's LedPinConfig is that one-line PinConfig.
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace Example {
// An enum logs by its enumerator name (remote_fmt reflects it on the host side); moodName()
// is the hand-written equivalent, so the tick line can show both next to each other.
enum class Mood : std::uint8_t { calm, curious, excited };

// How many moods there are, from the last enumerator: the wrap-around below cannot fall
// out of step with the enum when a mood is added.
constexpr auto moodCount = std::to_underlying(Mood::excited) + 1;

constexpr std::string_view moodName(Mood m) {
    switch(m) {
    case Mood::calm:    return "calm";
    case Mood::curious: return "curious";
    case Mood::excited: return "excited";
    }
    // The switch is exhaustive (MoodCount derives from the last enumerator), so this is
    // never reached: std::unreachable() says so, where a `return "?"` would hide a gap.
    std::unreachable();
}
}   // namespace Example

int main() {
    HW::logBoardBanner();

    // The two lines every Kvasir firmware starts with: which build is this, and why did the
    // chip start (power-on, watchdog, debugger ...). Kvasir::PM::resetCause() is an enum and
    // prints by name.
    UC_LOG_D("{}", CMakeGitVersion::fullVersion);
    UC_LOG_D("Reset cause: {}", Kvasir::PM::resetCause());

    // The levels. `debug` and `trace` are the only ones with a difference between the build
    // variants: `release` has no logging at all (every UC_LOG_x compiles to nothing), the
    // other three keep everything. MIN_LOG_LEVEL in CMake can raise the floor per variant.
    UC_LOG_T("trace: the noisiest level, for following a state machine step by step");
    UC_LOG_D("debug: values while developing");
    UC_LOG_I("info: the normal running commentary");
    UC_LOG_W("warn: something is off but handled");
    UC_LOG_E("error: an operation failed");
    UC_LOG_C("crit: the firmware cannot go on as intended");

    // Formatting. The syntax is std::format's; the formatting happens on the host.
    UC_LOG_I("integers: {} {} {}", 42, -7, 1'000'000U);
    UC_LOG_I("hex: {:#x} {:#06x}", 0xBEEF, 0x2A);
    UC_LOG_I("floats: {} {:.2f}", 3.14159f, 2.71828f);
    UC_LOG_I("bool {} char {} string {}", true, 'K', std::string_view{"a string_view"});
    UC_LOG_I("system clock {} MHz, crystal {} MHz",
             HW::clockSpeedValue / 1'000'000,
             HW::crystalSpeed / 1'000'000);

    // A rate limiter for a message that would otherwise flood the log: the first occurrence
    // is logged, then the 2nd, 4th, 8th ... and every line that gets through carries the
    // number that did not (" (+N not logged)"). Kvasir::RateLimiter<Clock> is the time-based
    // sibling (exponential backoff in seconds).
    Kvasir::CountLimiter<> noisy{};

    constexpr auto   period = 1s;
    HW::Every<Clock> second{period, Clock::now() + period};
    std::uint32_t    tick  = 0;
    std::uint32_t    loops = 0;

    while(true) {
        if(second.due()) {
            ++tick;
            apply(toggle(HW::Pin::led{}));

            // Uptime from the clock: a duration_cast to whole seconds. A duration is logged
            // as itself - the unit travels with the value, so "{}" prints "7s" and no format
            // string has to repeat the unit.
            auto const uptime
              = std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch());
            // The mood twice: as the enum (printed by name on the host) and via moodName().
            auto const mood = static_cast<Example::Mood>(tick % Example::moodCount);
            UC_LOG_I("tick {} at {}, mood {} ({})", tick, uptime, mood, Example::moodName(mood));

            // Something noisy: pretend it happens 10 times per tick.
            for(int i = 0; i < 10; ++i) {
                KVASIR_LOG_LIMITED(noisy.allow(), UC_LOG_W, "noisy event in tick {}", tick);
            }

            // A variable that exists only to be logged is still referenced in the `release`
            // variant: the no-log macro names its arguments, so no [[maybe_unused]] is needed.
            auto const loopsPerTick = loops;
            UC_LOG_D("{} loop turns in this tick", loopsPerTick);
            loops = 0;
        }
        ++loops;

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
