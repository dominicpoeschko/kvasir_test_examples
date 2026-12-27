// 229_probe_line_numbers: a log whose every line carries its number, for a host check that sees each line arrive once
// and in order - through a printer on the Kvasir probe (`--backend probe`) across a flash, a printer killed and
// started again on its log directory (the place it keeps there), and the probe reached over TCP and over USB. The
// image cannot see what the printer writes: it judges what it can see itself (its own log path lost nothing and kept
// its pace), host/check_lines.py judges the printer's files, host/bench.sh runs the whole tour.
//
// What it shows
//   - a log that never ends at a steady rate (a line every `linePeriod`), each line `LINES|<n>`, n from 0 at every
//     boot; a boot begins with `LINES|START|boot <b>|...` so a host tells the boots apart
//   - the loss ledger (uc_log::LossPolicy::Counted, `::lossLedger`, what the printer reads too) read by the image:
//     no record lost on the way into the RTT ring - a gap the host finds is then the printer's or the probe's
//   - the pace: every line logged within `lateMost` of its slot (HW::Every), the worst lateness in the summary
//   - LINES|DONE|ok=..|fail=.. once after `judgedLines`, then a `LINES|AT|...` checkpoint every `atEvery` lines, for
//     as long as the board runs
//   - a reset the image announces on request (`linesRequest`, poked by the host): `LINES|REBOOT|<n>` and
//     Kvasir::Bootrom::reboot(), which tells the printer first - for a flash or reset asked of the printer inside the
//     pause it keeps behind that announcement: the boot behind it is read whole behind its own START line
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;   // the log's clock too: the lines carry their time

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

// The host pokes 1 (kvasir_bench poke <tree> <target> linesRequest 1): the image announces a reset and reboots through
// the boot ROM. Zero again at every boot (.bss). Outside the anonymous namespace: the host finds it by its plain name.
extern std::uint32_t volatile linesRequest;
[[gnu::used]] std::uint32_t volatile linesRequest = 0;

namespace {
// 2000 lines a second, ~12 B each on the wire: 24 KB/s. The 16 KiB RTT ring holds ~1300 lines, 0.65 s of them; a
// printer killed and started again takes ~2.4 s - the probe reads on into the killed printer's place (its stream
// ring in front of the target's ring, kvasir_probe plans RTT_WHILE_AWAY) so nothing is lost across it. Away longer
// than that buffer: the target drops lines, counted, and the printer says so (the host check accepts only that).
constexpr std::chrono::microseconds linePeriod{500};
// a slot missed by more than this is a stall of the log path (the ring full, the line waiting): counted as late
constexpr std::chrono::microseconds lateMost{5000};
constexpr std::uint32_t             judgedLines = 20000;   // 10 s, then LINES|DONE
constexpr std::uint32_t             atEvery     = 20000;
static_assert(judgedLines % atEvery == 0,
              "the DONE line stands where a checkpoint would");

// Which boot this is, in .noInit: a debugger or watchdog reset keeps it (a flash resets the chip by its watchdog), a
// power cycle starts it again. Only a label for the host: the START line is what separates the boots.
struct Boots {
    static constexpr std::uint32_t magicValue = 0x11AE'5229U;
    std::uint32_t                  magic;
    std::uint32_t                  count;
};

[[gnu::section(".noInit")]] Boots volatile boots;

using Ledger = decltype(HW::ComBackend::lossLedger);

std::uint32_t lostSoFar() {
    std::uint32_t lost = HW::ComBackend::lossLedger.rings[Ledger::noRing].lost;
    for(std::size_t ring = 0; ring != Ledger::noRing; ++ring) {
        lost += HW::ComBackend::lossLedger.rings[ring].lost;
    }
    return lost;
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    if(boots.magic != Boots::magicValue) {
        boots.magic = Boots::magicValue;
        boots.count = 0;
    }
    boots.count              = boots.count + 1;
    std::uint32_t const boot = boots.count;
    UC_LOG_I("LINES|START|boot {}|a line every {}, judged after {} lines",
             boot,
             linePeriod,
             judgedLines);

    std::uint32_t const       lostAtStart = lostSoFar();
    std::uint32_t             late        = 0;
    std::chrono::microseconds worst{};
    std::uint32_t             n = 0;

    HW::Every<Clock> pace{linePeriod, Clock::now()};
    while(true) {
        Startup::run<Kvasir::Hook::MainLoop>();   // in the pause between two lines
        auto now = Clock::now();
        while(!pace.due(now)) { now = Clock::now(); }
        // how far behind its slot this line is: due() moved the schedule one period past the slot it just passed
        auto const behind = std::chrono::duration_cast<std::chrono::microseconds>(
          now - (pace.next() - pace.period()));
        worst = std::max(worst, behind);
        if(behind > lateMost) { ++late; }

        UC_LOG_I("LINES|{}", n);
        ++n;
        if(linesRequest == 1U) {
            UC_LOG_I("LINES|REBOOT|{}", n);
            Kvasir::Bootrom::reboot();
        }

        if(n % atEvery == 0) {
            std::uint32_t const lost = lostSoFar() - lostAtStart;
            if(n == judgedLines) {
                bool const     kept   = lost == 0;
                bool const     onTime = late == 0;
                unsigned const ok     = (kept ? 1U : 0U) + (onTime ? 1U : 0U);
                if(!kept) {
                    UC_LOG_E("LINES|FAIL|{} records lost on the way into the RTT ring", lost);
                }
                if(!onTime) {
                    UC_LOG_E("LINES|FAIL|{} lines later than {} (worst {})", late, lateMost, worst);
                }
                UC_LOG_I("LINES|DONE|ok={}|fail={}|boot {}|lines {}|lost {}|worst lateness {}",
                         ok,
                         2U - ok,
                         boot,
                         n,
                         lost,
                         worst);
            } else {
                UC_LOG_I("LINES|AT|boot {}|lines {}|lost {}|late {}|worst lateness {}",
                         boot,
                         n,
                         lost,
                         late,
                         worst);
            }
            pace.skipTo(Clock::now());   // the summary line's own time is no line's lateness
        }
    }
}

template struct Kvasir::Startup::Start<Startup>;
