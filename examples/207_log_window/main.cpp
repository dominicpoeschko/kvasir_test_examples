// 207_log_window: a log made to be looked at in the printer's window: once a second a round of every kind of line a
// window has to draw, and every 20th round a flood it has to keep up with.
//
// What it shows
//   - the six levels in one round, so a level filter or the level column has something to act on
//   - modules: Example::sensor's lines are module "window.sensor", Example::link's "window.link"
//     (UC_LOG_SCOPE_MODULE) - the window's module column (`m`) shows them
//   - a message of several lines: one log line, three rows in the window, the location on the last
//   - styled values (fmt::styled, REMOTE_FMT_USE_STYLED): terminal colours, an RGB colour, bold, underline - the style
//     travels as a flag byte and the colours, the window draws them as the message's own colours
//   - a metric (uc_log::metric): "value unit" in the line, a series for the metrics view
//   - a line longer than any terminal: the window cuts it with "…", the arrows shift the message
//   - text that looks like markup or a format string ({braces}, <b>, &amp;) arriving as an argument: shown as it is
//   - a flood: every 20th round, 3 s of floodPerMs lines a millisecond; the window follows at its own pace (it draws
//     at most 30 frames a second however many lines arrive) and answers keys at once; the round after it says how
//     many lines went out, the printer's lost count how many the link could not carry
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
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

namespace {
constexpr auto          period      = 1s;
constexpr std::uint32_t floodEvery  = 20;   // rounds
constexpr auto          floodLength = 3s;
// 10 lines a millisecond: 10 000 lines a second, about what a J-Link carries at 4 MHz SWD; a slower probe drops some,
// and the printer counts them
constexpr std::uint32_t floodPerMs = 10;
}   // namespace

namespace Example::sensor {
UC_LOG_SCOPE_MODULE("window.sensor");

namespace {
    void report(std::uint32_t round) {
        auto const millivolts = 3300 - static_cast<int>(round % 50) * 7;
        UC_LOG_I("sensor: supply {}",
                 uc_log::metric<"supply"_sc, "mV"_sc, "window"_sc>(millivolts));
        if(round % 7 == 3) { UC_LOG_W("sensor: supply below 3.0 V in round {}", round); }
    }
}   // namespace
}   // namespace Example::sensor

namespace Example::link {
UC_LOG_SCOPE_MODULE("window.link");

namespace {
    void report(std::uint32_t round) {
        UC_LOG_D("link: round {} sent, {} bytes", round, 12 + round % 5);
        if(round % 11 == 5) { UC_LOG_E("link: no answer in round {}", round); }
    }
}   // namespace
}   // namespace Example::link

namespace {
void styled([[maybe_unused]] std::uint32_t round) {
    // fmt::styled exists only where the log does: a release TU sees no fmt (174_log_switches). The styles are
    // constexpr: fmt's text_style operator| has a run-time error path (fmt::report_error) no firmware links, which an
    // LTO build at -Oz keeps when the | runs at run time
#ifdef USE_UC_LOG
    static constexpr auto good    = fmt::fg(fmt::terminal_color::green);
    static constexpr auto warning = fmt::fg(fmt::terminal_color::yellow) | fmt::emphasis::bold;
    static constexpr auto orange  = fmt::fg(fmt::rgb(255, 140, 0)) | fmt::emphasis::underline;
    static constexpr auto inverse
      = fmt::fg(fmt::terminal_color::black) | fmt::bg(fmt::terminal_color::cyan);
    UC_LOG_I("styled: {} {} {} {}",
             fmt::styled(std::string_view{"ok"}, good),
             fmt::styled(std::string_view{"warn"}, warning),
             fmt::styled(round, orange),
             fmt::styled(std::string_view{" inverse "}, inverse));
#endif
}

void round(std::uint32_t n) {
    UC_LOG_T("round {}: trace", n);
    UC_LOG_D("round {}: debug", n);
    UC_LOG_I("round {}: info {}", n, uc_log::metric<"round"_sc, ""_sc, "window"_sc>(n));
    UC_LOG_W("round {}: warn", n);
    UC_LOG_E("round {}: error", n);
    UC_LOG_C("round {}: crit", n);
    Example::sensor::report(n);
    Example::link::report(n);
    styled(n);
    UC_LOG_I("several lines:\n  first row of round {}\n  last row, the location after it", n);
    UC_LOG_I("a long line: {} {} {} {} {} {} {} {} (end of round {})",
             std::string_view{"alpha beta gamma delta epsilon zeta eta theta iota kappa"},
             std::string_view{"lambda mu nu xi omicron pi rho sigma tau upsilon"},
             std::string_view{"phi chi psi omega and the latin alphabet after them"},
             std::string_view{"a b c d e f g h i j k l m n o p q r s t u v w x y z"},
             std::string_view{"0123456789 0123456789 0123456789 0123456789 0123456789"},
             std::string_view{"more words so that the line ends past any window"},
             std::string_view{"it ends here, on the right of the shifted view"},
             std::string_view{"really"},
             n);
    UC_LOG_I("markup as text: {} {} {}",
             std::string_view{"{braces}"},
             std::string_view{"<b>not bold</b>"},
             std::string_view{"&amp;"});
}

std::uint32_t flood(std::uint32_t n) {
    std::uint32_t sent = 0;
    auto const    end  = Clock::now() + floodLength;
    auto          next = Clock::now();
    while(Clock::now() < end) {
        if(Clock::now() >= next) {
            for(std::uint32_t i = 0; i < floodPerMs; ++i) {
                UC_LOG_D("flood {} in round {}", sent, n);
                ++sent;
            }
            next += 1ms;
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();
    }
    return sent;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("207_log_window: a round every {}, a flood of {} lines a ms for {} every {} rounds",
             period,
             floodPerMs,
             floodLength,
             floodEvery);

    HW::Every<Clock> tick{period};
    std::uint32_t    n = 0;
    while(true) {
        if(tick.due()) {
            ++n;
            apply(toggle(HW::Pin::led{}));
            round(n);
            if(n % floodEvery == 0) {
                auto const sent = flood(n);
                UC_LOG_I("flood of round {}: {} lines in {}", n, sent, floodLength);
                tick.skipTo(Clock::now());
            }
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
