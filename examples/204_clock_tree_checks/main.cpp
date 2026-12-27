// 204_clock_tree_checks: the RP clock init's crystal check made explainable, and flash writes held to the clock the
// flash timing was made for. A RAM image: it reads only data through XIP, as an image a decryption stage loaded does,
// so it can run clk_sys at a clock its flash timing was not made for and look at what that does to a read and a write.
//
//   1. The boot's crystal check (Kvasir::Clocks::lastInitCrystalCheck(), DegradedBoot::Report::bootCrystal): why the
//      crystal counted as started - the counts against clk_ref on the ring oscillator, the ROSC as the stage before the
//      image left it, clk_ref's divisor; the ROSC's randomisation off afterwards (Clocks::roscRandomisationOff).
//   2. clk_sys counted against the crystal (Clocks::clkSysKhz()), and the flash timing trusted at it
//      (Clocks::xipTimingTrusted(), Clocks::onVerifiedFullClock()); the same answers on a count the caller made
//      (xipTimingTrustedAt(), onVerifiedFullClockAt()): no count of their own, for a report that must not wait one.
//   3. The ROSC as picotool's decryption stage leaves it - FREQ_RANGE HIGH, every drive 7, randomisation on, DIV 2 -
//      and the clock init run again on it the way a resus repair runs it: clk_ref divided by 20 instead of 4, the
//      randomisation off before the counts, the check settled, and the boot's own record kept apart.
//   4. clk_sys on the crystal (12 MHz) with the full clock's flash timing: xipTimingTrusted() false, Flash::Region's
//      erase and program refused; with the 200 MHz timing (RXDELAY 3 at CLKDIV 2) every word reads shifted - the
//      field failure - while under Flash::XipGuard (the boot ROM's own 03h timing, what Bootrom::explicitBuy reads
//      the TBYB sector with) it reads right. Back on PLL_SYS the erase goes through.
//
// Judges itself: CLKTREE|DONE|ok=..|fail=..
#include "Board.hpp"

#include <array>
#include <chip/rp_common/ClockOutput.hpp>
#include <chip/rp_common/DegradedBoot.hpp>
#include <chip/rp_common/FlashRegion.hpp>
#include <chip/rp_common/XipControl.hpp>
#include <chip/rp_common/XipTiming.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>
#include <utility>

#ifndef KVASIR_RAM_ONLY
    #error \
      "204_clock_tree_checks must be built RAM_ONLY: it runs clk_sys at a clock its flash timing was not made for"
#endif

using Clock = HW::TimerClock;   // clk_ref: the crystal, whatever clk_sys runs at

using namespace std::chrono_literals;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using Check    = Kvasir::Clocks::CrystalCheck;
using Outcome  = Check::Outcome;
using Degraded = Kvasir::Clocks::DegradedBoot<HW::ClockSettings>;
using ReadMode = Kvasir::Flash::XipReadMode;
using QMI      = ReadMode::QMI;
using Rosc     = Kvasir::Peripheral::ROSC::Registers<>;
using Clk      = Kvasir::Peripheral::CLOCKS::Registers<>;
using Fc       = Kvasir::Clocks::FrequencyCounter<HW::crystalSpeed>;

constexpr auto fullKhz    = static_cast<std::uint32_t>(HW::clockSpeedValue / 1'000);
constexpr auto crystalKhz = static_cast<std::uint32_t>(HW::crystalSpeed / 1'000);
// FC0_REF_KHZ the crystal check claims: clk_ref's ceiling on the ROSC (Rp::ChipTraits::clkRefOnRoscHzCeiling)
constexpr auto refCeilingKhz
  = static_cast<std::uint32_t>(Kvasir::Rp::ChipTraits::clkRefOnRoscHzCeiling / 1'000);
// CLK_REF_DIV for the decryption stage's ROSC: its 192 MHz undivided ceiling (Rp::ChipTraits::roscBaseHzCeiling)
// raised 2.5x for HIGH and 2x for the drives, over DIV 2, to clk_ref's 25 MHz ceiling
constexpr std::uint32_t decryptionStageRefDiv = 20;

// the sixth sector from the flash's end: 15 and 107 use the last two and the eleventh, i2c_testing the fourth and third
using Scratch = Kvasir::Flash::Region<HW::Board::flashBytes - 6 * Kvasir::Flash::sectorSize, 1>;

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("CLKTREE|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

bool within1Percent(std::uint32_t khz,
                    std::uint32_t want) {
    return khz > want - want / 100U && khz < want + want / 100U;
}

// clk_ref while the crystal was counted, from the record: FC0 reports clk_xosc as if clk_ref ran at refKhz, so
// clk_ref = refKhz * crystal / the count (in 1/32 kHz)
std::uint32_t clkRefKhzOf(Check const& c) {
    if(c.lastCount == 0) { return 0; }
    return static_cast<std::uint32_t>(std::uint64_t{c.refKhz} * crystalKhz * 32U / c.lastCount);
}

void logRecord(std::string_view which,
               Check const&     c) {
    UC_LOG_I(
      "CLKTREE|RECORD|{}|{}|STABLE after {} of {} reads|{} counts ({} zero), best run {} of {}, "
      "worst step {} "
      "on {}|counts {}..{}, last {}",
      which,
      Kvasir::Clocks::name(c.outcome),
      c.stablePolls,
      c.stableBound,
      c.counts,
      c.zeroCounts,
      c.bestRun,
      c.agree,
      c.worstStep,
      c.worstStepFrom,
      c.minCount,
      c.maxCount,
      c.lastCount);
    UC_LOG_I(
      "CLKTREE|SPLIT|{}|worst step in the settled run {} on {}|before it {} on {}|{} count(s) "
      "discarded",
      which,
      c.worstStepSettled,
      c.worstStepSettledFrom,
      c.worstStepBeforeSettled,
      c.worstStepBeforeSettledFrom,
      c.countsDiscarded);
    UC_LOG_I(
      "CLKTREE|REFERENCE|{}|ROSC found CTRL 0x{:08x} FREQA 0x{:08x}, randomisation {}|counted CTRL "
      "0x{:08x} "
      "FREQA 0x{:08x} DIV 0x{:04x}|CLK_REF_DIV {}, clk_ref ~{} kHz",
      which,
      c.roscCtrlFound,
      c.roscFreqaFound,
      std::string_view{c.randomisedFound ? "on" : "off"},
      c.roscCtrl,
      c.roscFreqa,
      c.roscDiv,
      c.clkRefDiv,
      clkRefKhzOf(c));
}

// The record's worst step split at the run that settled the check: worstStep is the larger half (the step before the
// run on a tie: it came first), the run's own step lies within the tolerance, the counts before the run are discarded
bool splitHolds(Check const& c) {
    bool const          runLarger = c.worstStepSettled > c.worstStepBeforeSettled;
    std::uint32_t const worst     = runLarger ? c.worstStepSettled : c.worstStepBeforeSettled;
    std::uint32_t const from = runLarger ? c.worstStepSettledFrom : c.worstStepBeforeSettledFrom;
    return c.outcome == Outcome::settled && c.countsDiscarded == c.counts - c.agree
        && worst == c.worstStep && from == c.worstStepFrom
        && c.worstStepSettled <= (c.worstStepSettledFrom >> c.toleranceShift);
}

bool randomisationOn() {
    auto const r
      = apply(read(Rosc::FREQA::ds0_random), read(Rosc::FREQA::ds1_random));   // one load
    return get<0>(r) != 0U || get<1>(r) != 0U;
}

// The ROSC's registers as found, to put them back (nothing runs from the ROSC then: clk_sys on PLL_SYS, clk_ref on
// the crystal, so neither the range nor the drives can glitch a clock in use)
struct RoscState {
    std::uint32_t ctrl;
    std::uint32_t freqa;
    std::uint32_t freqb;
    std::uint32_t div;
};

RoscState roscState() {
    using Kvasir::Register::readWhole;
    return {readWhole(Rosc::CTRL::FULLREGISTER),
            readWhole(Rosc::FREQA::FULLREGISTER),
            readWhole(Rosc::FREQB::FULLREGISTER),
            readWhole(Rosc::DIV::FULLREGISTER)};
}

// FREQA and FREQB take a write only with their password in it (RP2350 datasheet Tables 639/640: "Any other value in
// this field will set all drive strengths to 0"); DIV and CTRL write the whole snapshot
void restore(RoscState const& s) {
    using Kvasir::Register::writeWhole;
    constexpr std::uint32_t passwd = 0x9696'0000U;
    constexpr std::uint32_t fields = 0x0000'FFFFU;
    writeWhole(Rosc::DIV::FULLREGISTER, s.div);
    writeWhole(Rosc::FREQB::FULLREGISTER, passwd | (s.freqb & fields));
    writeWhole(Rosc::FREQA::FULLREGISTER, passwd | (s.freqa & fields));
    writeWhole(Rosc::CTRL::FULLREGISTER, s.ctrl);
}

// What picotool's decryption stage (enc_bootloader.c runtime_init_clocks) leaves: the drives reset, DIV 2, the range
// up one step at a time, every drive 7 with randomisation on, FREQB's drives 7 too
void asTheDecryptionStageLeavesIt() {
    using Kvasir::Register::value;
    apply(write(Rosc::FREQA::PASSWDValC::pass),
          write(Rosc::FREQA::ds0, value<0U>()),
          write(Rosc::FREQA::ds1, value<0U>()),
          write(Rosc::FREQA::ds2, value<0U>()),
          write(Rosc::FREQA::ds3, value<0U>()),
          clear(Rosc::FREQA::ds0_random),
          clear(Rosc::FREQA::ds1_random));
    using DivVal = Rosc::DIV::DIVVal;   // PASS (0xaa00) + the divisor (RP2350 Table 643)
    apply(write(Rosc::DIV::div,
                value<DivVal, static_cast<DivVal>(std::to_underlying(DivVal::pass) + 2U)>()));
    apply(write(Rosc::CTRL::FREQ_RANGEValC::medium));
    apply(write(Rosc::CTRL::FREQ_RANGEValC::high));
    apply(write(Rosc::FREQA::PASSWDValC::pass),
          write(Rosc::FREQA::ds0, value<7U>()),
          write(Rosc::FREQA::ds1, value<7U>()),
          write(Rosc::FREQA::ds2, value<7U>()),
          write(Rosc::FREQA::ds3, value<7U>()),
          set(Rosc::FREQA::ds0_random),
          set(Rosc::FREQA::ds1_random));
    apply(write(Rosc::FREQB::PASSWDValC::pass),
          write(Rosc::FREQB::ds4, value<7U>()),
          write(Rosc::FREQB::ds5, value<7U>()),
          write(Rosc::FREQB::ds6, value<7U>()),
          write(Rosc::FREQB::ds7, value<7U>()));
}

// clk_sys on clk_ref (the crystal) or back on its aux input (PLL_SYS): the glitchless mux, CLK_SYS_SELECTED one-hot
// over SRC (RP2350 datasheet Table 593), waited for bounded
bool clkSysOnCrystal(bool crystal) {
    using Src = Clk::CLK_SYS_CTRL::SRCVal;
    std::uint32_t const want
      = 1U << std::to_underlying(crystal ? Src::clk_ref : Src::clksrc_clk_sys_aux);
    if(crystal) {
        apply(write(Clk::CLK_SYS_CTRL::SRCValC::clk_ref));
    } else {
        apply(write(Clk::CLK_SYS_CTRL::SRCValC::clksrc_clk_sys_aux));
    }
    for(std::uint32_t polls = 100'000; polls != 0; --polls) {
        if(static_cast<std::uint32_t>(apply(read(Clk::CLK_SYS_SELECTED::clk_sys_selected))) == want)
        {
            return true;
        }
    }
    return false;
}

// M0_TIMING with RXDELAY and CLKDIV replaced; the QMI is idle (nothing here fetches from flash)
void timing(std::uint32_t t) {
    Kvasir::Core::IrqGuard const guard{};
    ReadMode::apply(t);
}

constexpr std::uint32_t withRxdelayClkdiv(std::uint32_t t,
                                          std::uint32_t rxdelay,
                                          std::uint32_t clkdiv) {
    using Kvasir::Register::deposit;
    using T = QMI::M0_TIMING;
    return (t & ~(T::rxdelay.mask | T::clkdiv.mask)) | deposit(T::rxdelay, rxdelay)
         | deposit(T::clkdiv, clkdiv);
}

void logTiming(std::string_view where) {
    auto const t = apply(read(QMI::M0_TIMING::rxdelay), read(QMI::M0_TIMING::clkdiv));   // one load
    UC_LOG_I("CLKTREE|TIMING|{}|M0_TIMING RXDELAY {} CLKDIV {}",
             where,
             static_cast<std::uint32_t>(get<0>(t)),
             static_cast<std::uint32_t>(get<1>(t)));
}

constexpr std::size_t patternWords = Scratch::pageBytes / 4;
using Page                         = std::array<std::uint32_t, patternWords>;

constexpr Page pattern = [] {
    Page          p{};
    std::uint32_t x = 0x2468'ACE1U;
    for(auto& w : p) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        w = x;
    }
    return p;
}();

Page readBack() {
    Page p{};
    static_cast<void>(Scratch::read(0, std::as_writable_bytes(std::span{p})));
    return p;
}

std::uint32_t wordsDiffering(Page const& p) {
    std::uint32_t n = 0;
    for(std::size_t i = 0; i != patternWords; ++i) {
        if(p[i] != pattern[i]) { ++n; }
    }
    return n;
}

void bootRecord() {
    auto const boot = Kvasir::Clocks::lastInitCrystalCheck();
    judge(boot.has_value(), "the boot's crystal check left its record");
    if(!boot) { return; }
    logRecord("boot", *boot);
    judge(boot->outcome == Outcome::settled && boot->measured && boot->counts >= boot->agree,
          "the boot's check settled (XoscMeasured, at least `agree` counts)");
    judge(splitHolds(*boot),
          "the worst step split at the settled run: worstStep the larger half, the counts before "
          "the run discarded");
    judge(clkRefKhzOf(*boot) != 0 && clkRefKhzOf(*boot) <= refCeilingKhz,
          "clk_ref ran within its 25 MHz ceiling while the crystal was counted");
    auto const report = Degraded::report();
    judge(report.bootCrystal.has_value() && report.bootCrystal->counts == boot->counts
            && report.bootCrystal->lastCount == boot->lastCount,
          "DegradedBoot::Report::bootCrystal is the boot's record");
    judge(!randomisationOn(), "the ROSC's randomisation is off after the clock init");
}

void timingAtFullClock() {
    auto const khz = Kvasir::Clocks::clkSysKhz();
    logTiming("full clock");
    UC_LOG_I("CLKTREE|CLK_SYS|{} kHz against the crystal", khz);
    judge(within1Percent(khz, fullKhz), "clk_sys counts at the full clock against the crystal");
    judge(Kvasir::Clocks::xipTimingTrusted(), "xipTimingTrusted() at the full clock");
    judge(Kvasir::Clocks::onVerifiedFullClock(), "onVerifiedFullClock()");
    judge(!Degraded::report().slowFlash, "the flash on its full timing (no slowFlash)");

    // the same answers on a count the caller made: true on this one, false on none (0) and on one at half the clock
    judge(Kvasir::Clocks::xipTimingTrustedAt(khz) && Kvasir::Clocks::onVerifiedFullClockAt(khz),
          "xipTimingTrustedAt() / onVerifiedFullClockAt() on that count");
    judge(!Kvasir::Clocks::xipTimingTrustedAt(0) && !Kvasir::Clocks::onVerifiedFullClockAt(0)
            && !Kvasir::Clocks::xipTimingTrustedAt(khz / 2)
            && !Kvasir::Clocks::onVerifiedFullClockAt(khz / 2),
          "both false on no count and on a count at half the clock");
    // and no count of their own: FC0 keeps a clk_xosc count made before them, and they are back at once - the
    // counting ones take a clk_sys count each, 0.98 us x 2^8 of FC0_INTERVAL 8 (RP2350 datasheet, FC0_INTERVAL)
    static_cast<void>(Fc::measure(Kvasir::Clocks::Source::xosc));
    using Kvasir::Register::readWhole;
    std::uint32_t const xoscResult = readWhole(Clk::FC0_RESULT::FULLREGISTER);
    auto const          t0         = Clock::now();
    bool const          onCount
      = Kvasir::Clocks::xipTimingTrustedAt(khz) && Kvasir::Clocks::onVerifiedFullClockAt(khz);
    auto const          t1      = Clock::now();
    std::uint32_t const afterAt = readWhole(Clk::FC0_RESULT::FULLREGISTER);
    bool const          counted
      = Kvasir::Clocks::xipTimingTrusted() && Kvasir::Clocks::onVerifiedFullClock();
    auto const          t2         = Clock::now();
    std::uint32_t const afterCount = readWhole(Clk::FC0_RESULT::FULLREGISTER);
    UC_LOG_I(
      "CLKTREE|AT|on the caller's count {}, FC0_RESULT 0x{:08x} -> 0x{:08x}|counting {}, "
      "FC0_RESULT -> "
      "0x{:08x}",
      t1 - t0,
      xoscResult,
      afterAt,
      t2 - t1,
      afterCount);
    judge(
      onCount && afterAt == xoscResult && t1 - t0 < 20us,
      "the ...At() queries count nothing: FC0 still holds the clk_xosc count, back in under 20 us");
    judge(counted && afterCount != xoscResult && t2 - t1 >= 490us,
          "xipTimingTrusted() and onVerifiedFullClock() count clk_sys again, ~0.25 ms each");
}

void decryptionStageRosc() {
    auto const          boot  = Kvasir::Clocks::lastInitCrystalCheck();
    RoscState const     found = roscState();
    std::uint32_t const saved = ReadMode::currentTiming();
    asTheDecryptionStageLeavesIt();
    UC_LOG_I(
      "CLKTREE|ROSC|as the decryption stage leaves it: CTRL 0x{:08x} FREQA 0x{:08x} FREQB 0x{:08x} "
      "DIV 0x{:08x}",
      Kvasir::Register::readWhole(Rosc::CTRL::FULLREGISTER),
      Kvasir::Register::readWhole(Rosc::FREQA::FULLREGISTER),
      Kvasir::Register::readWhole(Rosc::FREQB::FULLREGISTER),
      Kvasir::Register::readWhole(Rosc::DIV::FULLREGISTER));
    judge(randomisationOn(), "the ROSC randomised, HIGH, every drive 7, DIV 2 (set up)");

    // the clock init again, interrupts masked, as a resus repair runs it; then the flash timing found before it
    Kvasir::Clocks::InitResult result{};
    {
        Kvasir::Core::IrqGuard const guard{};
        HW::ClockSettings::coreClockInit();
        result = Kvasir::Clocks::initResult();
        if(result == Kvasir::Clocks::InitResult::ok) { ReadMode::apply(saved); }
    }
    judge(result == Kvasir::Clocks::InitResult::ok,
          "the clock init finished on the decryption stage's ROSC");
    auto const again = Kvasir::Clocks::lastInitCrystalCheck();
    if(again) { logRecord("again", *again); }
    judge(again && again->randomisedFound
            && static_cast<std::uint32_t>(again->roscCtrlFound & 0xFFFU)
                 == std::to_underlying(Rosc::CTRL::FREQ_RANGEVal::high),
          "the record found the ROSC randomised, HIGH");
    judge(again && again->clkRefDiv == decryptionStageRefDiv,
          "CLK_REF_DIV 20 for the raised ROSC (4 for the A3+ boot ROM's)");
    judge(again && clkRefKhzOf(*again) != 0 && clkRefKhzOf(*again) <= refCeilingKhz,
          "clk_ref within its ceiling while counted");
    judge(again && again->outcome == Outcome::settled,
          "the check settled against the de-randomised ROSC");
    judge(again && splitHolds(*again), "the rerun's worst step split holds too");
    judge(!randomisationOn() && static_cast<std::uint32_t>(apply(read(Rosc::FREQA::ds3))) == 7U,
          "randomisation off, the drives kept as found");
    auto const kept = Degraded::report().bootCrystal;
    judge(boot && kept && kept->clkRefDiv == boot->clkRefDiv
            && (!again || again->clkRefDiv != boot->clkRefDiv),
          "the boot's record kept apart from the rerun's");
    judge(within1Percent(Kvasir::Clocks::clkSysKhz(), fullKhz)
            && Kvasir::Clocks::onVerifiedFullClock(),
          "back at the full clock, verified");

    restore(found);
    judge(Kvasir::Register::readWhole(Rosc::CTRL::FULLREGISTER) == found.ctrl
            && Kvasir::Register::readWhole(Rosc::DIV::FULLREGISTER) == found.div,
          "the ROSC put back as found");
}

void writesHeldToTheClock() {
    std::uint32_t const full = ReadMode::currentTiming();
    // a known page at the full clock
    bool const wrote = Scratch::erase(0) && Scratch::program(0, std::as_bytes(std::span{pattern}));
    judge(wrote && wordsDiffering(readBack()) == 0,
          "erase + program at the full clock, read back right");

    if(!clkSysOnCrystal(true)) {
        judge(false, "clk_sys switched to the crystal");
        return;
    }
    auto const slowKhz = Kvasir::Clocks::clkSysKhz();
    logTiming("on the crystal");
    UC_LOG_I("CLKTREE|CLK_SYS|{} kHz against the crystal", slowKhz);
    judge(within1Percent(slowKhz, crystalKhz), "clk_sys on the crystal, counted");
    judge(!Kvasir::Clocks::xipTimingTrusted(),
          "xipTimingTrusted() false: the full timing at 12 MHz");
    // the caller's count is the answer's: this one says 12 MHz, an old one taken at the full clock would say trusted
    judge(!Kvasir::Clocks::xipTimingTrustedAt(slowKhz)
            && Kvasir::Clocks::xipTimingTrustedAt(fullKhz),
          "xipTimingTrustedAt() false on this count, true on a full-clock one: as old as the count "
          "it is given");
    judge(!Kvasir::Clocks::onVerifiedFullClockAt(fullKhz),
          "onVerifiedFullClockAt() false on any count: clk_sys is not on PLL_SYS");
    judge(!Scratch::erase(0), "Flash::Region::erase refused");
    judge(!Scratch::program(0, std::as_bytes(std::span{pattern})),
          "Flash::Region::program refused");
    UC_LOG_I(
      "CLKTREE|READ|full timing at 12 MHz: {} of {} words differ (RXDELAY = CLKDIV samples on the "
      "edge)",
      wordsDiffering(readBack()),
      patternWords);

    // the 200 MHz timing (RXDELAY 3 at CLKDIV 2) at 12 MHz: the sample lands in the next bit, every word shifted
    timing(withRxdelayClkdiv(full, 3, 2));
    logTiming("200 MHz timing on the crystal");
    Page const          shifted = readBack();
    std::uint32_t const bad     = wordsDiffering(shifted);
    UC_LOG_I(
      "CLKTREE|READ|RXDELAY 3 CLKDIV 2 at 12 MHz: {} of {} words differ, word 0 0x{:08x} for "
      "0x{:08x}",
      bad,
      patternWords,
      shifted[0],
      pattern[0]);
    judge(bad == patternWords, "the 200 MHz timing at 12 MHz reads every word wrong");
    judge(!Kvasir::Clocks::xipTimingTrusted(), "xipTimingTrusted() false for it too");

    // what Bootrom::explicitBuy reads the TBYB sector with: under XipGuard the boot ROM's flash_exit_xip sets its own
    // 03h at CLKDIV 12, RXDELAY 2 (flash_select_xip_read_mode) - right at any clock up to the full one
    std::uint32_t romRxdelay = 0;
    std::uint32_t romClkdiv  = 0;
    Page          underRom{};
    {
        Kvasir::Flash::XipDisabler    xip{};
        Kvasir::Core::IrqGuard const  guard{};
        Kvasir::Flash::XipGuard const off{xip};
        auto const                    t
          = apply(read(QMI::M0_TIMING::rxdelay), read(QMI::M0_TIMING::clkdiv));   // one load
        romRxdelay = static_cast<std::uint32_t>(get<0>(t));
        romClkdiv  = static_cast<std::uint32_t>(get<1>(t));
        underRom   = readBack();
    }
    UC_LOG_I(
      "CLKTREE|READ|under XipGuard at 12 MHz: M0_TIMING RXDELAY {} CLKDIV {}, {} of {} words "
      "differ",
      romRxdelay,
      romClkdiv,
      wordsDiffering(underRom),
      patternWords);
    judge(romClkdiv != 0 && romRxdelay < romClkdiv && wordsDiffering(underRom) == 0,
          "under XipGuard (Bootrom::explicitBuy's read): the boot ROM's own timing reads right at "
          "12 MHz");

    timing(full);
    if(!clkSysOnCrystal(false)) {
        judge(false, "clk_sys back on PLL_SYS");
        return;
    }
    judge(within1Percent(Kvasir::Clocks::clkSysKhz(), fullKhz)
            && Kvasir::Clocks::xipTimingTrusted(),
          "back on PLL_SYS: trusted again");
    bool const    erased = Scratch::erase(0);
    Page const    blank  = readBack();
    std::uint32_t ff     = 0;
    for(auto const w : blank) {
        if(w == 0xFFFF'FFFFU) { ++ff; }
    }
    judge(erased && ff == patternWords, "and the erase goes through");
}
}   // namespace

int main() {
    HW::logBoardBanner();
    bootRecord();
    timingAtFullClock();
    decryptionStageRosc();
    writesHeldToTheClock();
    bool const started = HW::ClockSettings::crystalStarted();
    auto const tried   = Kvasir::Clocks::lastTryCrystalCheck();
    judge(started && tried && tried->outcome == Outcome::alreadyOnCrystal,
          "a run-time try with clk_ref on the crystal: alreadyOnCrystal, recorded");
    UC_LOG_I("CLKTREE|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

// the reset entry and vector table
template struct Kvasir::Startup::Start<Startup>;
