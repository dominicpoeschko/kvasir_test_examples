// 177_boot_guard_external: the boot-loop guard where the reset pin is an external watchdog. A board whose hang ends in
// a reset through the pin (a supervisor chip on RUN) would see each such reset as "external" - neutral - and never
// reach the boot-loop limit. With `countExternal` the guard counts it as a failed run; and because a reset through the
// pin powers the RP2350's SRAM down (the guard's record with it), the state is mirrored into two flash sectors by a
// `restore()` / `mirror()` pair in the guard's Config.
//
// The board's probe drives the pin (`kvasir_bench.py reset <build> <target> --line`): every boot logs
// `BGEXT|BOOT|...` with the verdict, the failed runs in a row and whether the state came from the mirror, and checks
// that the mirror holds what SRAM holds. A plain `kvasir_bench.py reset` (SYSRESETREQ) is a reset of the cores alone:
// CHIP_RESET still names the RUN-pin reset before it, and the chip-reset mark (chip_rp_common ResetCauseRules.hpp)
// makes it `core_reset` / software request - not counted. A run is never marked healthy by itself: `poke ...
// healthyRequest 1` does it.
//
// What it shows
//   - BootGuard Config `countExternal`: a reset through the reset pin is Failure::external, counted like a watchdog
//     hang, up to the limit (3: "the policy runs")
//   - BootGuard Config `restore(ResetKind)` / `mirror(State const&)`: the state kept outside SRAM - here a
//     Kvasir::Flash::CellStore - restored only when the SRAM record is gone and only after a reset through the pin
//   - the quiet boot at DEBUG, a boot after failed runs at WARN (Guard::quietBoot)
//   - RP reset cause: a RUN-pin reset is `run_low` (external), a debugger's SYSRESETREQ after it `core_reset`
//     (software request): PM::resetSources() says `chip_reset_earlier` when CHIP_RESET is an earlier boot's
#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/FlashRegion.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/BootGuard.hpp>
#include <kvasir/Runtime/CellStore.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace BG = Kvasir::BootGuard;

// Two sectors 8 and 7 from the end of the flash: clear of 15's and 107's (the last two, 15's eleventh).
constexpr std::uint32_t flashEnd = HW::Board::flashBytes;
using MirrorRegion = Kvasir::Flash::Region<flashEnd - 8 * Kvasir::Flash::sectorSize, 2>;
using MirrorStore  = Kvasir::Flash::CellStore<MirrorRegion, BG::State>;

namespace Mirror {
// This boot's: whether restore() was asked, with which reset, and whether it returned the copy.
inline std::uint32_t volatile restoreAsked{};
inline std::uint32_t volatile restored{};
inline Kvasir::ResetKind askedWith{};
inline std::uint32_t volatile mirrorWrites{};
inline std::uint32_t volatile mirrorFailures{};
}   // namespace Mirror

struct GuardConfig {
    static constexpr std::uint16_t limit = 3;
    // the reset pin is the external watchdog's
    static constexpr bool countExternal = true;

    // Trust the copy only after a reset through the pin: any other reset that loses SRAM (power-on, or a boot-ROM
    // update, whose reboot is a watchdog timeout) is a fresh start.
    static std::optional<BG::State> restore(Kvasir::ResetKind kind) {
        Mirror::restoreAsked = 1;
        Mirror::askedWith    = kind;
        if(kind != Kvasir::ResetKind::external) { return std::nullopt; }
        BG::State s{};
        if(!MirrorStore::load(s)) { return std::nullopt; }
        Mirror::restored = 1;
        return s;
    }

    static void mirror(BG::State const& s) {
        Mirror::mirrorWrites = Mirror::mirrorWrites + 1;
        if(!MirrorStore::store(s)) { Mirror::mirrorFailures = Mirror::mirrorFailures + 1; }
    }
};

using Guard = BG::Guard<GuardConfig, Clock>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Guard,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
// Written through the printer: 1 marks this run healthy.
std::uint32_t volatile healthyRequest{};

int ok   = 0;
int fail = 0;

void check(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("BGEXT|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("BGEXT|CHECK|{}|FAIL", what);
    }
}

bool sameState(BG::State const& a,
               BG::State const& b) {
    return a.bootCount == b.bootCount && a.consecutive == b.consecutive && a.total == b.total
        && a.lastFailure == b.lastFailure && a.lastDetail == b.lastDetail && a.flags == b.flags;
}

bool mirrorMatches() {
    BG::State  copy{};
    auto const sram = BG::state.load();
    return MirrorStore::load(copy) && sram && sameState(copy, *sram);
}

std::string_view kindName(Kvasir::ResetKind k) {
    switch(k) {
    case Kvasir::ResetKind::powerOn:         return "power-on";
    case Kvasir::ResetKind::brownOut:        return "brown-out";
    case Kvasir::ResetKind::external:        return "external";
    case Kvasir::ResetKind::watchdogTimeout: return "watchdog timeout";
    case Kvasir::ResetKind::watchdogForced:  return "watchdog forced";
    case Kvasir::ResetKind::softwareRequest: return "software request";
    case Kvasir::ResetKind::debugger:        return "debugger";
    case Kvasir::ResetKind::lowPower:        return "low power";
    case Kvasir::ResetKind::unknown:         return "unknown";
    }
    return "?";
}
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const& r = Guard::report();
    bool const  chipResetEarlier
      = (Kvasir::PM::resetSources() & Kvasir::PM::ResetSource::chipResetEarlier)
     != Kvasir::PM::ResetSource::none;
    UC_LOG_I(
      "BGEXT|BOOT|{}|{}|{} in a row|last {}|reset {}|chip reset {}|restore {}|from mirror {}",
      r.state.bootCount,
      BG::name(r.verdict),
      r.state.consecutive,
      BG::name(static_cast<BG::Failure>(r.state.lastFailure)),
      kindName(Kvasir::PM::resetKind()),
      std::string_view{chipResetEarlier ? "earlier" : "this boot's"},
      std::string_view{Mirror::restoreAsked != 0 ? kindName(Mirror::askedWith) : "not asked"},
      std::string_view{Mirror::restored != 0 ? "yes" : "no"});

    check(Mirror::mirrorWrites == 1 && Mirror::mirrorFailures == 0,
          "the boot's state mirrored once");
    check(mirrorMatches(), "the mirror holds what SRAM holds");
    // (fresh: neither SRAM nor the mirror had a state - the first boot after the sectors were erased)
    check(Kvasir::PM::resetKind() != Kvasir::ResetKind::external
            || r.verdict == BG::Verdict::failure || r.verdict == BG::Verdict::planned
            || (r.verdict == BG::Verdict::fresh && Mirror::restored == 0),
          "a reset through the pin is a failed run");
    // a reset of the cores alone (a debugger's SYSRESETREQ) leaves CHIP_RESET naming the reset before it: never external
    check(!chipResetEarlier
            || (Kvasir::PM::resetCause() == Kvasir::PM::ResetCause::coreReset
                && Kvasir::PM::resetKind() == Kvasir::ResetKind::softwareRequest)
            || Kvasir::PM::resetKind() == Kvasir::ResetKind::watchdogTimeout
            || Kvasir::PM::resetKind() == Kvasir::ResetKind::watchdogForced
            || Kvasir::PM::resetKind() == Kvasir::ResetKind::debugger,
          "a reset of the cores alone is not external");
    check(Guard::quietBoot(r)
            == (r.state.consecutive == 0 && r.verdict != BG::Verdict::failure
                && r.verdict != BG::Verdict::stillHalted),
          "quiet exactly without failed runs");
    UC_LOG_I("BGEXT|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms, Clock::now() + 500ms};
    while(true) {
        if(healthyRequest == 1) {
            healthyRequest = 0;
            Guard::markHealthy();
            UC_LOG_I("BGEXT|HEALTHY|mirror {}|{} in a row",
                     std::string_view{mirrorMatches() ? "matches" : "DIFFERS"},
                     BG::state.load() ? BG::state.load()->consecutive : 0xFFFF);
        }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
