// 115_coverage: llvm source coverage of a running board - Kvasir::Coverage in the Startup list, the `coverage` variant,
// `kvasir_bench.py coverage`.
//
// What it shows
//   - which source regions ran, read live while the board keeps running: a classifier with a branch the input never
//     reaches, and a path only a write from the host (`requested`) reaches
//   - that the other four variants build the same list: Kvasir::Coverage is an empty entry there
//
// Judged by the host: `kvasir_bench.py coverage build 115_coverage_coverage` reports `rare()` and classify's negative
// branch uncovered, and covers rare() after `requested` was set to 1.
#include "Board.hpp"
#include "Periodic.hpp"
#include "kvasir/Util/Coverage.hpp"

#include <array>
#include <chrono>
#include <cstddef>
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
                                         HW::LedPinConfig,
                                         Kvasir::Coverage>;

// the host writes 1 here to take the rare path (a name of its own: kvasir_bench and llvm-nm find it as `requested`)
extern std::uint32_t volatile requested;
std::uint32_t volatile requested{};

namespace {
[[gnu::noinline]] int classify(int x) {
    if(x < 0) { return -1; }   // never: the input below is never negative
    switch(x % 4) {
    case 0:  return 10;
    case 1:  return 11;
    case 2:  return 12;
    default: return 13;
    }
}

[[gnu::noinline]] void rare() { UC_LOG_I("COV|RARE|taken"); }
}   // namespace

int main() {
    HW::logBoardBanner();
#ifdef KVASIR_COVERAGE
    UC_LOG_I("115_coverage: coverage on, manifest status {}, {} pieces",
             Kvasir::Coverage::manifest.status,
             Kvasir::Coverage::manifest.count);
#else
    UC_LOG_I("115_coverage: coverage off (not the coverage variant)");
#endif
    std::uint32_t      loops{};
    std::array<int, 5> seen{};
    HW::Every<Clock>   tick{1ms};
    HW::Every<Clock>   blink{500ms};
    while(true) {
        if(tick.due()) {
            auto const c = classify(static_cast<int>(loops % 4));
            ++seen[static_cast<std::size_t>(c < 0 ? 4 : c - 10)];
            if(++loops == 1000) { UC_LOG_I("COV|DONE|loops={}|first={}", loops, seen[0]); }
        }
        if(requested != 0) {
            requested = 0;
            rare();
        }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
