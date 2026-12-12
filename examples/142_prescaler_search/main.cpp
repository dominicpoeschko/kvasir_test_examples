// 142_prescaler_search: the divider searches of kvasir/Util/Prescaler.hpp for hardware whose dividers are not a
// range - a list with gaps (Prescaler::fromList) and powers of two (Prescaler::fromPowerOfTwo with Pow2) - and an
// error too small for ppm (Result::errorPpb). Everything is computed and static_asserted at compile time; the board
// prints the table and checks it once more at run time. Judges itself: PRESCALER|DONE|ok=..|fail=..
//
// What it shows
//   - fromList on the SAM D21 TC prescaler: DIV1, 2, 4, 8, 16, 64, 256, 1024 (SAM D21/DA1 data sheet DS40001882L,
//     30.8.1 CTRLA.PRESCALER - no /32, no /128), so 2 MHz from 48 MHz is /16 (3 MHz), where a range would give /24
//   - fromPowerOfTwo with Pow2{minExp, maxExp} on the SAM D21 GCLK generator with DIVSEL = 1: the source divided by
//     2^(GENDIV.DIV + 1) (15.8.4 GENCTRL.DIVSEL), so minExp = 1; DIV[7:0] of generators 3-8 reaches 512 = 2^9
//     (15.8.5 GENDIV), so maxExp = 9; the register value is the exponent - 1
//   - Result::errorPpb next to errorPpm: 3 MHz for a wanted 2 999 999 Hz is 0 ppm rounded, 333 ppb
//   - the chip-agnostic header: the numbers are a SAM D21's, the example runs on any board (RP here)
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Prescaler.hpp>
#include <string_view>

namespace P = Kvasir::Prescaler;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         HW::SystickClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
// SAM D21 TC CTRLA.PRESCALER, value 0x0 .. 0x7 (data sheet 30.8.1)
constexpr std::array<std::uint32_t, 8> tcDividers{1, 2, 4, 8, 16, 64, 256, 1024};
// the GCLK generator's DIVSEL = 1 range: 2^1 .. 2^9 (15.8.4, 15.8.5)
constexpr P::Pow2 gclkPow2{.minExp = 1, .maxExp = 9};

constexpr std::uint64_t dfll = 48'000'000;   // GCLK_TC / the generator's source: the DFLL48M

constexpr auto tc750k   = P::fromList(dfll, 750'000, tcDividers);
constexpr auto tc2M     = P::fromList(dfll, 2'000'000, tcDividers);
constexpr auto range2M  = P::fromRange(dfll, 2'000'000, {.first = 1, .last = 1024});
constexpr auto tc100k   = P::fromList(dfll, 100'000, tcDividers);
constexpr auto tcNear3M = P::fromList(dfll, 2'999'999, tcDividers);
constexpr auto gclk1M   = P::fromPowerOfTwo(dfll, 1'000'000, gclkPow2);
constexpr auto gclk100k = P::fromPowerOfTwo(dfll, 100'000, gclkPow2);

// exact integer arithmetic: error = round((achieved - wanted) / wanted * scale)
static_assert(tc750k.setting == 64
              && tc750k.achieved
                   == P::Rational{48'000'000,
                                  64}
              && tc750k.errorPpm(750'000) == 0);
static_assert(tc2M.setting == 16 && tc2M.errorPpm(2'000'000) == 500'000,
              "no /32 or /24: /16 is the nearest");
static_assert(range2M.setting == 24 && range2M.errorPpm(2'000'000) == 0,
              "a range would have /24");
static_assert(tc100k.setting == 1024 && tc100k.errorPpm(100'000) == -531'250);
static_assert(tcNear3M.setting == 16 && tcNear3M.errorPpm(2'999'999) == 0
                && tcNear3M.errorPpb(2'999'999) == 333,
              "1e9 / 2999999 = 333.3: below half a ppm, 333 ppb");
static_assert(gclk1M.setting == 6 && gclk1M.errorPpm(1'000'000) == -250'000,
              "48 MHz / 2^6 = 750 kHz, GENDIV.DIV 5");
static_assert(gclk100k.setting == 9 && gclk100k.errorPpb(100'000) == -62'500'000,
              "48 MHz / 2^9 = 93.75 kHz, GENDIV.DIV 8: maxExp stops it");

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

// the row as computed, checked once more on the target against the numbers above
template<typename R>
void row(std::string_view what,
         R const&         r,
         std::uint64_t    wanted,
         std::uint32_t    wantSetting,
         std::int64_t     wantPpb) {
    bool const good = r.found && r.setting == wantSetting && r.errorPpb(wanted) == wantPpb;
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("PRESCALER|ROW|{}|wanted {} Hz|setting {}|achieved {}/{} Hz|{} ppm|{} ppb|{}",
             what,
             wanted,
             static_cast<std::uint32_t>(r.setting),
             r.achieved.num,
             r.achieved.den,
             r.errorPpm(wanted),
             r.errorPpb(wanted),
             std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "142_prescaler_search: SAM D21 TC and GCLK dividers from 48 MHz, computed at compile time");

    row("TC fromList", tc750k, 750'000, 64, 0);
    row("TC fromList (gap: no /32)", tc2M, 2'000'000, 16, 500'000'000);
    row("for comparison fromRange 1..1024", range2M, 2'000'000, 24, 0);
    row("TC fromList", tc100k, 100'000, 1024, -531'250'000);
    row("TC fromList, ppm rounds to 0", tcNear3M, 2'999'999, 16, 333);
    row("GCLK fromPowerOfTwo (exponent)", gclk1M, 1'000'000, 6, -250'000'000);
    row("GCLK fromPowerOfTwo, maxExp 9", gclk100k, 100'000, 9, -62'500'000);
    UC_LOG_I("PRESCALER|DONE|ok={}|fail={}", ok, fail);

    HW::Every<HW::SystickClock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
