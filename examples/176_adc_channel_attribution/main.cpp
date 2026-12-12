// 176_adc_channel_attribution: the DMA ADC stream checks that every buffer's samples are on the
// channels its count says, against the hardware, and never hands over one it cannot prove.
// Two channels whose values cannot be confused - A0 pulled up to 3.3 V by its own pad and the
// on-die temperature sensor (about 0.7 V) - so a sample on the wrong channel shows at once.
// The example runs the stream at 500 kS/s (DIV = 0, conversions back to back) and breaks it with
// a held-off DMA (a FIFO overrun), then at 10 kS/s and breaks it with an AINSEL write in the
// middle of a buffer (a sample gained or lost, as a stray conversion after a realign would).
// One `ADCATTR|CHECK|...|ok` line per check, then `ADCATTR|DONE|ok=..|fail=..`.
//
// What it shows
//   - ADCDmaBehavior's callback `(span, firstSlot)`: sample i of a buffer is on
//     `Adc::channelAt(firstSlot, i)`; with an odd buffer length the first slot alternates
//   - the end-of-buffer check: a buffer whose count AINSEL does not confirm, or that saw a FIFO
//     overrun, is dropped, the stream realigned, and `Adc::misalignments()` / `Adc::overruns()`
//     count it - no wrong sample ever reaches the callback
//   - that the check holds at DIV = 0, where a conversion is always in flight: the round robin
//     moves AINSEL when a conversion completes (RP2040 datasheet 4.9.2.3, RP2350 12.4.3.3), so
//     an in-flight one does not confuse it
#include "AdcChannels.hpp"
#include "Board.hpp"
#include "Buses.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::TimerClock;

// A0 and the temperature sensor, back to back: 96 ADC clocks a conversion, 500 kS/s.
struct AdcConfig : HW::AdcConfig<true, HW::Pin::a0> {
    static constexpr auto sampleRate           = 500'000;
    static constexpr auto callbackFunctionSize = 8;
};

struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

// Odd, so consecutive buffers start on different channels (firstSlot 0, 1, 0, ...).
constexpr std::size_t bufferSamples = 333;

using Adc = Kvasir::ADC::
  ADCDmaBehavior<AdcConfig, Dma, Dma::Channel::ch0, Dma::Priority::high, bufferSamples>;
using AdcRegs = Adc::Regs;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Adc>;

namespace {
constexpr std::uint8_t pinChannel  = HW::Adc::channelOf(HW::Pin::a0{});
constexpr std::uint8_t tempChannel = HW::Adc::tempChannel;

// 12-bit counts of 3.3 V full scale. The pulled-up pin reads near 4095 (a sample right after
// the sensor's 0.7 V shares the sampling capacitor's charge with the pad, so not quite), the
// sensor 0.6..0.85 V (870 at 27 degC: RP2350 datasheet 12.4.6). Far apart on purpose.
constexpr std::uint16_t pinAtLeast  = 2400;   // 1.93 V
constexpr std::uint16_t tempAtMost  = 1600;   // 1.29 V
constexpr std::uint16_t tempAtLeast = 400;    // 0.32 V

// Written in the DMA interrupt only (load + store, no read-modify-write call on the M0+).
std::atomic<std::uint32_t> buffers{0};
std::atomic<std::uint32_t> samples{0};
std::atomic<std::uint32_t> wrong{0};       // samples outside their channel's range
std::atomic<std::uint32_t> oddStarts{0};   // buffers with firstSlot != 0
std::atomic<std::uint16_t> lastPin{0};
std::atomic<std::uint16_t> lastTemp{0};

// Requests from the loop, taken by the interrupt.
std::atomic<bool> injectShift{false};
std::atomic<bool> injectOverrun{false};

void bump(std::atomic<std::uint32_t>& c,
          std::uint32_t               n = 1) {
    c.store(c.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
}

// A request the loop raised; load + store, no exchange (a library call on the M0+).
bool taken(std::atomic<bool>& request) {
    if(!request.load(std::memory_order_relaxed)) { return false; }
    request.store(false, std::memory_order_relaxed);
    return true;
}

bool inRange(std::uint8_t  channel,
             std::uint16_t v) {
    return channel == pinChannel ? v >= pinAtLeast : (v >= tempAtLeast && v <= tempAtMost);
}

// Breaks the count while the next buffer fills: AINSEL moved to the other channel repeats or
// skips one conversion, as one sample gained or lost. Only between two conversions (READY 1,
// at 10 kS/s nearly always): during one, a completion between the read and the write would
// step AINSEL to the very channel written, and nothing would shift.
void shiftAinsel() {
    for(int i = 0; i < 100'000; ++i) {
        if(get<0>(apply(read(AdcRegs::CS::ready))) != 0) { break; }
    }
    auto const          now   = static_cast<std::uint8_t>(get<0>(apply(read(AdcRegs::CS::ainsel))));
    std::uint32_t const other = now == pinChannel ? tempChannel : pinChannel;
    apply(write(AdcRegs::CS::ainsel, other));
}

// Holds the DMA off until the FIFO overflows (8 entries: RP2040 datasheet 4.9.2.4, RP2350
// 12.4.3.4): FCS.OVER is set, the check sees it at the end of this buffer.
void forceOverrun() {
    apply(clear(AdcRegs::FCS::dreq_en));
    for(int i = 0; i < 100'000; ++i) {
        if(get<0>(apply(read(AdcRegs::FCS::over))) != 0) { break; }
    }
    apply(set(AdcRegs::FCS::dreq_en));
}

void onBuffer(std::span<std::uint16_t> completed,
              std::size_t              firstSlot) {
    std::uint32_t bad = 0;
    for(std::size_t i = 0; i < completed.size(); ++i) {
        auto const ch = Adc::channelAt(firstSlot, i);
        if(!inRange(ch, completed[i])) { ++bad; }
        (ch == pinChannel ? lastPin : lastTemp).store(completed[i], std::memory_order_relaxed);
    }
    bump(wrong, bad);
    bump(samples, static_cast<std::uint32_t>(completed.size()));
    if(firstSlot != 0) { bump(oddStarts); }
    bump(buffers);

    if(taken(injectShift)) { shiftAinsel(); }
    if(taken(injectOverrun)) { forceOverrun(); }
}

int ok   = 0;
int fail = 0;

void check(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("ADCATTR|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("ADCATTR|CHECK|{}|FAIL", what);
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
    std::uint32_t buffers, wrong, oddStarts, misalignments, overruns;
};

Counts counts() {
    return {buffers.load(std::memory_order_relaxed),
            wrong.load(std::memory_order_relaxed),
            oddStarts.load(std::memory_order_relaxed),
            Adc::misalignments(),
            Adc::overruns()};
}

void logCounts(std::string_view phase) {
    auto const c = counts();
    UC_LOG_I(
      "ADCATTR|{}|buffers {}, {} starting off channel 0, wrong samples {}, misalignments {}, "
      "overruns {}, last A0 {} temp {}",
      phase,
      c.buffers,
      c.oddStarts,
      c.wrong,
      c.misalignments,
      c.overruns,
      lastPin.load(std::memory_order_relaxed),
      lastTemp.load(std::memory_order_relaxed));
}

/// A clean run of `d`: buffers arrive, none is wrong, none is dropped.
void cleanRun(std::string_view phase,
              Clock::duration  d,
              std::uint32_t    minBuffers) {
    auto const before = counts();
    auto const until  = Clock::now() + d;
    bool       logged = false;
    while(Clock::now() < until) {
        auto const now = counts();
        if(!logged
           && (now.misalignments != before.misalignments || now.overruns != before.overruns))
        {
            logged = true;
            UC_LOG_W("ADCATTR|{}|first drop after {} buffers ({} misaligned, {} overrun)",
                     phase,
                     now.buffers - before.buffers,
                     now.misalignments - before.misalignments,
                     now.overruns - before.overruns);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
    auto const after = counts();
    logCounts(phase);
    check(after.buffers - before.buffers >= minBuffers, "buffers arrive");
    check(after.wrong == before.wrong, "every sample on its channel");
    check(after.oddStarts > before.oddStarts, "buffers start on either channel");
    check(after.misalignments == before.misalignments && after.overruns == before.overruns,
          "no buffer dropped");
}

constexpr std::uint32_t injections = 5;

// One at a time: the callback takes a request only with a buffer it is handed, and the buffer
// an injection breaks is never handed over - so the next request waits until this one was taken
// and the broken buffer has ended (a buffer is 33 ms at 10 kS/s).
template<std::atomic<bool>& Request>
void inject() {
    for(std::uint32_t i = 0; i < injections; ++i) {
        Request.store(true, std::memory_order_relaxed);
        auto const until = Clock::now() + 500ms;
        while(Request.load(std::memory_order_relaxed) && Clock::now() < until) {
            StackProtector::turn();
            Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: degraded-boot switch-up
        }
        waitFor(100ms);
    }
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "176_adc_channel_attribution: A0 (GPIO{}, channel {}, pulled up) and the temperature "
      "sensor (channel {}), {} samples a buffer",
      Kvasir::Io::pinNumber(HW::Pin::a0{}),
      pinChannel,
      tempChannel,
      bufferSamples);

    // The driver leaves the ADC pin without pulls; this pad's pull-up gives A0 a known level.
    using Pad = Kvasir::Peripheral::PADS_BANK0::Registers<>::GPIO<Kvasir::Io::pinNumber(
      HW::Pin::a0{})>::PAD;
    apply(set(Pad::pue));

    Adc::start([](std::span<std::uint16_t> completed, std::size_t firstSlot) {
        onBuffer(completed, firstSlot);
    });

    // The first buffers are not judged: the interrupt's first run fetches its code into a
    // cold XIP cache, and an RP2040 sanitize image then takes longer than the FIFO's 8 entries
    // (16 us at 500 kS/s) - the driver drops that buffer as an overrun, as it should.
    waitFor(100ms);

    // 500 kS/s: a buffer every 666 us.
    cleanRun("500kS/s", 1s, 1000);

    auto const wrongBefore = wrong.load(std::memory_order_relaxed);
    auto const overBefore  = Adc::overruns();
    inject<injectOverrun>();
    logCounts("overrun");
    check(Adc::overruns() - overBefore == injections, "every overrun caught");
    check(wrong.load(std::memory_order_relaxed) == wrongBefore, "no overrun buffer handed over");

    // 10 kS/s: DIV = 4799 (a conversion per 4800 ADC clocks, RP2040 datasheet 4.9.2.2,
    // RP2350 12.4.3.2), idle between conversions. Written while the stream is stopped.
    Adc::stop();
    apply(write(AdcRegs::DIV::_int, Kvasir::Register::value<4799U>()),
          write(AdcRegs::DIV::frac, Kvasir::Register::value<0U>()));
    Adc::start([](std::span<std::uint16_t> completed, std::size_t firstSlot) {
        onBuffer(completed, firstSlot);
    });
    cleanRun("10kS/s", 1s, 20);

    auto const misBefore = Adc::misalignments();
    inject<injectShift>();
    logCounts("shifted");
    check(Adc::misalignments() - misBefore == injections, "every shift caught as a misalignment");
    check(wrong.load(std::memory_order_relaxed) == wrongBefore, "no shifted buffer handed over");

    UC_LOG_I("ADCATTR|DONE|ok={}|fail={}", ok, fail);

    while(true) {
        logCounts("idle");
        apply(toggle(HW::Pin::led{}));
        waitFor(1s);
    }
}

template struct Kvasir::Startup::Start<Startup>;
