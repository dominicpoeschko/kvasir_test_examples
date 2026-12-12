// 178_adc_isr_attribution: the interrupt-driven ADC stream (ADCIsrBehavior) checks the channel
// of every drained batch against the hardware before a single sample reaches the callback.
// Two channels whose values cannot be confused - A0 pulled up to 3.3 V by its own pad and the
// on-die temperature sensor (about 0.7 V) - so a sample on the wrong channel shows at once.
// The example runs the stream at 50 kS/s, then breaks it twice over: a FIFO overrun (the ADC
// interrupt masked until FCS.OVER), and a stolen sample (one FIFO entry read behind the
// driver's back: its count is one short, which no FIFO flag reports), then stops and restarts
// it. One `ADCISR|CHECK|...|ok` line per check, then `ADCISR|DONE|ok=..|fail=..`.
//
// What it shows
//   - ADCIsrBehavior's check after each drain: AINSEL must name the channel the count says comes
//     next (samples delivered + drained + FIFO LEVEL); a mismatch seen twice, or FCS.OVER /
//     UNDER, drops the drained samples, realigns on the first channel, and `Adc::misalignments()`
//     / `Adc::overruns()` count it - no misattributed sample reaches the callback
//   - the drained samples are delivered only after the check passed
//   - what the interrupt costs, timed by SysTick on the processor clock around the driver's
//     handler (both chips: the RP2040's M0+ has no cycle counter)
#include "AdcChannels.hpp"
#include "Board.hpp"
#include "Buses.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::TimerClock;

// A0 and the temperature sensor, paced: DIV.INT 959, a conversion every 960 ADC clocks (RP2040
// datasheet 4.9.2.2, RP2350 12.4.3.2) - 20 us a sample, room for the handler on both chips.
struct AdcConfig : HW::AdcConfig<true, HW::Pin::a0> {
    static constexpr auto sampleRate           = 50'000;
    static constexpr auto callbackFunctionSize = 8;
};

using Adc     = Kvasir::ADC::ADCIsrBehavior<AdcConfig>;
using AdcRegs = Adc::Regs;
using SysTick = Kvasir::Peripheral::SYSTICK::Registers<>;

namespace {
// Cycles of one handler run (SysTick counts down; 24 bits: Armv6-M ARM DDI0419E B3.3.5).
std::uint32_t isrMin{0xFFFF'FFFF};
std::uint32_t isrMax{0};
std::uint64_t isrSum{0};
std::uint32_t isrRuns{0};
std::uint32_t readCost{0};   // two SysTick reads back to back, taken off every run

[[gnu::always_inline]] inline std::uint32_t sysTickNow() {
    return apply(read(SysTick::CVR::current));
}
}   // namespace

// The driver's handler, timed: the Startup list takes this entry instead of Adc, so the vector
// is the wrapper (name hiding of Isr).
struct TimedAdc : Adc {
    static void timedIsr() {
        auto const t0 = sysTickNow();
        Adc::onIsr();
        auto const t1  = sysTickNow();
        auto const raw = (t0 - t1) & 0x00FF'FFFFU;
        auto const c   = raw > readCost ? raw - readCost : 0U;
        isrMin         = c < isrMin ? c : isrMin;
        isrMax         = c > isrMax ? c : isrMax;
        isrSum += c;
        ++isrRuns;
    }

    using Isr = Kvasir::Nvic::IsrsFor<std::addressof(timedIsr), typename Adc::InterruptIndexs>;
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         TimedAdc>;

namespace {
constexpr std::uint8_t pinChannel  = HW::Adc::channelOf(HW::Pin::a0{});
constexpr std::uint8_t tempChannel = HW::Adc::tempChannel;

// 12-bit counts of 3.3 V full scale: the pulled-up pin near 4095, the sensor 0.6..0.85 V (870 at
// 27 degC: RP2350 datasheet 12.4.6). Far apart on purpose (the same bounds as 176).
constexpr std::uint16_t pinAtLeast  = 2400;   // 1.93 V
constexpr std::uint16_t tempAtMost  = 1600;   // 1.29 V
constexpr std::uint16_t tempAtLeast = 400;    // 0.32 V

// Written in the ADC interrupt only (load + store, no read-modify-write call on the M0+).
std::atomic<std::uint32_t> samples{0};
std::atomic<std::uint32_t> wrong{0};   // samples outside their channel's range
std::atomic<std::uint16_t> lastPin{0};
std::atomic<std::uint16_t> lastTemp{0};

void bump(std::atomic<std::uint32_t>& c) {
    c.store(c.load(std::memory_order_relaxed) + 1U, std::memory_order_relaxed);
}

void onSample(std::uint8_t  channel,
              std::uint16_t v) {
    bool const good
      = channel == pinChannel ? v >= pinAtLeast : (v >= tempAtLeast && v <= tempAtMost);
    if(!good) { bump(wrong); }
    (channel == pinChannel ? lastPin : lastTemp).store(v, std::memory_order_relaxed);
    bump(samples);
}

void startStream() {
    Adc::start([](std::uint8_t channel, std::uint16_t v) { onSample(channel, v); });
}

int ok   = 0;
int fail = 0;

void check(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("ADCISR|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("ADCISR|CHECK|{}|FAIL", what);
    }
}

void waitFor(Clock::duration d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

struct Counts {
    std::uint32_t samples, wrong, misalignments, overruns;
};

Counts counts() {
    return {samples.load(std::memory_order_relaxed),
            wrong.load(std::memory_order_relaxed),
            Adc::misalignments(),
            Adc::overruns()};
}

void logCounts(std::string_view phase) {
    auto const c = counts();
    UC_LOG_I(
      "ADCISR|{}|samples {}, wrong samples {}, misalignments {}, overruns {}, last A0 {} "
      "temp {}",
      phase,
      c.samples,
      c.wrong,
      c.misalignments,
      c.overruns,
      lastPin.load(std::memory_order_relaxed),
      lastTemp.load(std::memory_order_relaxed));
}

void resetCost() {
    apply(Kvasir::Nvic::makeDisable(typename Adc::InterruptIndexs{}));
    isrMin  = 0xFFFF'FFFF;
    isrMax  = 0;
    isrSum  = 0;
    isrRuns = 0;
    apply(Kvasir::Nvic::makeEnable(typename Adc::InterruptIndexs{}));
}

void logCost(std::string_view phase) {
    apply(Kvasir::Nvic::makeDisable(typename Adc::InterruptIndexs{}));
    auto const runs = isrRuns;
    auto const mn   = isrMin;
    auto const mx   = isrMax;
    auto const sum  = isrSum;
    apply(Kvasir::Nvic::makeEnable(typename Adc::InterruptIndexs{}));
    UC_LOG_I("ADCISR|cost|{}|{} runs, cycles min {} avg {} max {} (core clock {} Hz)",
             phase,
             runs,
             runs == 0 ? 0U : mn,
             runs == 0 ? 0U : static_cast<std::uint32_t>(sum / runs),
             mx,
             HW::clockSpeedValue);
}

/// A clean run of `d`: samples arrive at the rate, none is wrong, none is dropped.
void cleanRun(std::string_view phase,
              Clock::duration  d,
              std::uint32_t    minSamples) {
    auto const before = counts();
    resetCost();
    waitFor(d);
    auto const after = counts();
    logCounts(phase);
    logCost(phase);
    check(after.samples - before.samples >= minSamples, "samples arrive");
    check(after.wrong == before.wrong, "every sample on its channel");
    check(after.misalignments == before.misalignments && after.overruns == before.overruns,
          "nothing dropped");
}

constexpr std::uint32_t injections = 5;

template<typename F>
void masked(F&& f) {
    apply(Kvasir::Nvic::makeDisable(typename Adc::InterruptIndexs{}));
    f();
    apply(Kvasir::Nvic::makeEnable(typename Adc::InterruptIndexs{}));
}

// The interrupt held off until the FIFO overflows (8 entries, 160 us here: RP2040 datasheet
// 4.9.2.4, RP2350 12.4.3.4): FCS.OVER is set, conversions were lost.
void forceOverrun() {
    masked([] {
        for(int i = 0; i < 100'000; ++i) {
            if(get<0>(apply(read(AdcRegs::FCS::over))) != 0) { break; }
        }
    });
}

// One FIFO entry read behind the driver's back: the hardware converted one sample more than the
// driver will count, so every later sample would be one channel off - and no flag says so.
void stealSample() {
    masked([] {
        for(int i = 0; i < 100'000; ++i) {
            if(get<0>(apply(read(AdcRegs::FCS::level))) != 0) { break; }
        }
        apply(read(AdcRegs::FIFO::val));
    });
}

template<typename F>
void inject(F&& f) {
    for(std::uint32_t i = 0; i < injections; ++i) {
        f();
        waitFor(50ms);
    }
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "178_adc_isr_attribution: A0 (GPIO{}, channel {}, pulled up) and the temperature "
      "sensor (channel {}), {} S/s",
      Kvasir::Io::pinNumber(HW::Pin::a0{}),
      pinChannel,
      tempChannel,
      AdcConfig::sampleRate);

    // The driver leaves the ADC pin without pulls; this pad's pull-up gives A0 a known level.
    using Pad = Kvasir::Peripheral::PADS_BANK0::Registers<>::GPIO<Kvasir::Io::pinNumber(
      HW::Pin::a0{})>::PAD;
    apply(set(Pad::pue));

    // SysTick free-running on the processor clock, no interrupt (DDI0419E B3.3.3, B3.3.4); the
    // example's clock is the TIMER, nothing else uses SysTick here.
    apply(write(SysTick::RVR::reload, 0x00FF'FFFFU));
    apply(write(SysTick::CSR::CLKSOURCEValC::processor), set(SysTick::CSR::enable));
    {
        auto const a = sysTickNow();
        auto const b = sysTickNow();
        readCost     = (a - b) & 0x00FF'FFFFU;
    }

    startStream();
    waitFor(100ms);

    // 50 kS/s: 50 000 samples a second.
    cleanRun("50kS/s", 1s, 45'000);

    auto const wrongBefore = wrong.load(std::memory_order_relaxed);
    auto const overBefore  = Adc::overruns();
    inject(forceOverrun);
    logCounts("overrun");
    check(Adc::overruns() - overBefore == injections, "every overrun caught");
    check(wrong.load(std::memory_order_relaxed) == wrongBefore, "no overrun sample delivered");

    auto const misBefore = Adc::misalignments();
    inject(stealSample);
    logCounts("stolen");
    check(Adc::misalignments() - misBefore == injections, "every stolen sample caught");
    check(wrong.load(std::memory_order_relaxed) == wrongBefore,
          "no misattributed sample delivered");

    // stop() and start() again: start() waits out a conversion in flight before AINSEL.
    Adc::stop();
    startStream();
    cleanRun("restarted", 1s, 45'000);

    UC_LOG_I("ADCISR|DONE|ok={}|fail={}", ok, fail);

    while(true) {
        logCounts("idle");
        apply(toggle(HW::Pin::led{}));
        waitFor(1s);
    }
}

template struct Kvasir::Startup::Start<Startup>;
