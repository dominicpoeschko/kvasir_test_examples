// 112_late_boot_lines: lines written some time after a boot, for checking that a log printer keeps every line of a
// boot it started itself (kvasir_bench.py reset / flash through the printer) and of one it did not. Each boot
// writes one line at once, busy-waits, writes three more, then one a second. Every line carries the boot's number,
// kept in .noInit, so a line from this boot cannot be mistaken for an older boot's bytes left in the RTT ring.
//
// What it shows
//   - a boot counter in .noInit (survives a debugger or watchdog reset, not a power cycle) that tells one boot's
//     log from the next, though the boot itself is deterministic, timestamps included
//   - a busy-wait right after the boot line (the window in which a printer that started the boot is still
//     setting up its session), its length chosen per boot from a table, or fixed by a word written over the probe
//   - when a debugger is attached in the first 3 s (DHCSR.C_DEBUGEN, Kvasir::ImageCheck::CoreDebug; the M33 only):
//     every edge with its time, and the bit at each late line. A backend gated on that bit (psu302's DbgPres) drops
//     every line written while it is clear - and a printer's own reset clears it until its next session connects
//   - the boot report (Kvasir::Boot::Report<> in the Startup list) as the first line, before main
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/ImageCheck.hpp>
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
// The boot counter and the delay override, in .noInit. `fixedDelayMs` is written over the probe (the printer's
// control-socket `write`) when one delay is to be repeated: Magic in `fixedMagic`, the delay in `fixedDelayMs`.
struct Boots {
    static constexpr std::uint32_t magicValue      = 0x1A7E'B007U;
    static constexpr std::uint32_t fixedMagicValue = 0xF1ED'DE1AU;
    std::uint32_t                  magic;
    std::uint32_t                  count;
    std::uint32_t                  fixedMagic;
    std::uint32_t                  fixedDelayMs;
};

[[gnu::section(".noInit")]] Boots volatile boots;

// without an override the boots go round these
constexpr std::array<std::uint32_t, 5> delays{5, 40, 100, 500, 1500};

using Debug = Kvasir::ImageCheck::CoreDebug;

// C_DEBUGEN's edges in the first WatchTime after the boot, polled by the busy-wait and the main loop
constexpr auto watchTime = 3s;

struct DebugEdges {
    static constexpr std::size_t   max = 16;
    std::array<std::uint32_t, max> atUs{};
    std::array<bool, max>          to{};
    std::size_t                    count{};
    std::size_t                    missed{};
    bool                           atBoot{};
    bool                           last{};

    void start() {
        atBoot = Debug::attached();
        last   = atBoot;
    }

    bool poll() {
        bool const now = Debug::attached();
        if(now != last) {
            last = now;
            if(count < max) {
                atUs[count] = static_cast<std::uint32_t>(
                  std::chrono::duration_cast<std::chrono::microseconds>(
                    Clock::now().time_since_epoch())
                    .count());
                to[count] = now;
                ++count;
            } else {
                ++missed;
            }
        }
        return now;
    }
};

std::string_view onOff(bool on) { return on ? "set" : "clear"; }
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    if(boots.magic != Boots::magicValue) {
        boots.magic = Boots::magicValue;
        boots.count = 0;
    }
    boots.count           = boots.count + 1;
    std::uint32_t const n = boots.count;
    bool const fx = boots.fixedMagic == Boots::fixedMagicValue && boots.fixedDelayMs <= 10'000U;
    std::uint32_t const delayMs = fx ? boots.fixedDelayMs : delays[n % delays.size()];

    DebugEdges edges{};
    edges.start();
    UC_LOG_I("LATE|EARLY|boot={}|delay={}ms|{}|debugen={}",
             n,
             delayMs,
             std::string_view{fx ? "fixed" : "table"},
             Debug::readable ? onOff(edges.atBoot) : std::string_view{"unreadable"});

    auto const t0 = Clock::now();
    while(Clock::now() - t0 < std::chrono::milliseconds{delayMs}) { edges.poll(); }

    for(std::uint32_t i = 1; i <= 3; ++i) {
        UC_LOG_I("LATE|LINE|boot={}|{}/3|after {}ms|debugen={}",
                 n,
                 i,
                 delayMs,
                 onOff(edges.poll()));
    }

    HW::Every<Clock> second{1s, Clock::now() + 1s};
    std::uint32_t    s        = 0;
    bool             reported = !Debug::readable;
    while(true) {
        if(!reported) {
            edges.poll();
            if(Clock::now() - t0 >= watchTime) {
                reported = true;
                UC_LOG_I("LATE|DEBUGEN|boot={}|at boot {}|{} edge(s) in {}|{} more not kept",
                         n,
                         onOff(edges.atBoot),
                         edges.count,
                         watchTime,
                         edges.missed);
                for(std::size_t i = 0; i != edges.count; ++i) {
                    UC_LOG_I("LATE|EDGE|boot={}|{}|at {}us", n, onOff(edges.to[i]), edges.atUs[i]);
                }
            }
        }
        if(second.due()) {
            ++s;
            UC_LOG_I("LATE|TICK|boot={}|s={}", n, s);
        }
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

// The Startup list becomes the reset handler, the vector table and the call to main.
template struct Kvasir::Startup::Start<Startup>;
