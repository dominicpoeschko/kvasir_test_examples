// 24_adc_dma_capture: the ADC free-running at 100 kS/s into DMA ping-pong buffers; every
// full buffer is reduced to minimum, maximum, mean and RMS in the DMA interrupt and the
// loop reports them. pico-examples' dma_capture and microphone_adc.
//
// What it shows
//   - Kvasir::ADC::ADCDmaBehavior<Config, Dma, channel, priority, BufferSize>: the ADC
//     samples continuously into the FIFO, the DMA drains it into one buffer while the
//     other is handed to the callback, and the driver re-arms the channel by itself; a
//     buffer whose samples the driver cannot prove are on their channels (a FIFO overrun,
//     a sample gained or lost) never reaches the callback, the driver realigns and counts
//     it (Adc::overruns(), Adc::misalignments())
//   - a callback in interrupt context that does a bounded amount of arithmetic (the
//     standard algorithms over the buffer, in the narrowest integers that provably hold
//     the sums) and hands a small result to the loop through a pair of slots and an
//     atomic sequence number, re-checked after the copy so a slot the interrupt took back
//     mid-copy is read again rather than logged torn - a bounded number of times
//   - what the numbers mean: a signal on A0 (a microphone module, a function generator, a
//     finger on the pin) shows as peak-to-peak and RMS in volts
#include "AdcChannels.hpp"
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <functional>
#include <kvasir/StartUp/StartUp.hpp>
#include <limits>
#include <span>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// 100 kS/s from the 48 MHz ADC clock: a 480-cycle period, exact. The 8 bytes of callback
// storage hold the captureless lambda below.
using AdcConfig = HW::AdcStreamConfig<100'000, 8, HW::Pin::a0>;

// One DMA channel, the ADC's. Priority 3, the lowest: the buffer callback below runs in
// this interrupt and reduces a thousand samples, some tens of microseconds, which must
// not hold off the log backend's or the clock's interrupts - and it still finishes well
// inside the 10 ms it has before the other buffer is full.
struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

// 1000 samples per buffer: a callback every BufferPeriod (10 ms at 100 kS/s).
constexpr std::size_t bufferSamples = 1000;
constexpr auto        bufferPeriod  = std::chrono::duration_cast<std::chrono::microseconds>(
  std::chrono::microseconds{1s} * bufferSamples / AdcConfig::sampleRate);
static_assert(bufferPeriod == 10ms);

using Adc = Kvasir::ADC::
  ADCDmaBehavior<AdcConfig, Dma, Dma::Channel::ch0, Dma::Priority::high, bufferSamples>;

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
/// What one buffer reduces to. Every field is a 12-bit count, so the four fit in
/// std::uint16_t; the deviation's RMS cannot exceed the range either.
struct Stats {
    std::uint16_t min{};
    std::uint16_t max{};
    std::uint16_t mean{};
    std::uint16_t rmsAc{};   // of the deviation from the mean
    std::uint32_t sequence{};
};

// The widths the reduction needs, proven rather than assumed: the sum of a buffer of
// 12-bit counts fits 32 bits, one squared deviation fits a signed 32, and only the sum of
// the squares needs 64.
static_assert(bufferSamples * HW::Adc::maxCount <= std::numeric_limits<std::uint32_t>::max(),
              HW::msg("the sum of ",
                      bufferSamples,
                      " 12-bit samples does not fit 32 bits"));
static_assert(std::uint32_t{HW::Adc::maxCount} * HW::Adc::maxCount
                <= static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()),
              "a squared 12-bit deviation fits a signed 32-bit int");

// Two slots: the interrupt writes the one the loop is not reading. `buffers` is bumped
// before a slot is written, `published` after it is complete (release); the loop reads
// `published` before the slot (acquire) and `buffers` after its copy, so a copy that
// overlapped a write of the same slot is detected and taken again.
constexpr std::size_t        slotCount = 2;
std::array<Stats, slotCount> slots{};
std::atomic<std::uint32_t>   published{0};   // sequence number; slot = sequence % 2
std::atomic<std::uint32_t>   buffers{0};

constexpr std::size_t slotOf(std::uint32_t sequence) { return sequence % slotCount; }

void reduce(std::span<std::uint16_t> samples) {
    auto const seq = buffers.fetch_add(1, std::memory_order_relaxed) + 1;
    auto&      s   = slots[slotOf(seq)];

    auto const [lo, hi] = std::ranges::minmax(samples);
    auto const sum      = std::ranges::fold_left(samples, std::uint32_t{0}, std::plus{});
    auto const mean     = static_cast<std::uint16_t>(sum / samples.size());
    auto const sumSq    = std::ranges::fold_left(samples,
                                                 std::uint64_t{0},
                                                 [mean](std::uint64_t acc, std::uint16_t v) {
                                                  auto const d
                                                    = static_cast<std::int32_t>(v) - mean;
                                                  return acc + static_cast<std::uint32_t>(d * d);
                                                 });

    s.min  = lo;
    s.max  = hi;
    s.mean = mean;
    // Single precision: the M33's FPU has no double, the M0+ none at all, and 12 bits of
    // result do not need 53 of mantissa.
    s.rmsAc = static_cast<std::uint16_t>(
      std::sqrt(static_cast<float>(sumSq) / static_cast<float>(samples.size())));
    s.sequence = seq;
    published.store(seq, std::memory_order_release);
}

/// The buffer callback, in the DMA interrupt. One channel, so every sample is A0's and the
/// first slot is always 0; a buffer that lost samples to a FIFO overrun never gets here.
void onBuffer(std::span<std::uint16_t> completed,
              std::size_t              firstSlot) {
    static_cast<void>(firstSlot);
    reduce(completed);
}

enum class NoStats : std::uint8_t {
    noBufferYet,   // before the first buffer completed
    gaveUp         // every attempt overlapped a write of the slot being copied
};

// A copy of a slot takes a microsecond and the interrupt takes a slot back every 10 ms,
// so one retry is already generous; the bound is what turns "cannot happen" into a log
// line if it ever does.
constexpr int latestAttempts = 3;

/// The latest complete slot, copied; empty before the first buffer. Retries while the
/// interrupt is writing the slot being copied (a write of the *other* slot is fine).
std::expected<Stats,
              NoStats>
latest() {
    for(int attempt = 0; attempt < latestAttempts; ++attempt) {
        auto const seq = published.load(std::memory_order_acquire);
        if(seq == 0) { return std::unexpected{NoStats::noBufferYet}; }
        Stats const copy = slots[slotOf(seq)];
        std::atomic_thread_fence(std::memory_order_acquire);
        if(buffers.load(std::memory_order_relaxed) < seq + 2) { return copy; }
    }
    return std::unexpected{NoStats::gaveUp};
}

/// The same 12-bit-to-volts conversion 06_adc uses, from common/Units.hpp, as the number of
/// volts a log line wants: the quantity does the arithmetic, the format string names the unit.
constexpr float volts(std::uint16_t counts) {
    return HW::Adc::toVolts(counts).numerical_value_in(HW::si::volt);
}

constexpr auto logPeriod = 500ms;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "24_adc_dma_capture: A0 (GPIO{}, ADC channel {}) at {} kS/s, {} samples per buffer "
      "({}), a line every {}",
      Kvasir::Io::pinNumber(HW::Pin::a0{}),
      HW::Adc::channelOf(HW::Pin::a0{}),
      AdcConfig::sampleRate / 1000,
      bufferSamples,
      bufferPeriod,
      logPeriod);

    // The callback runs in the DMA interrupt with the completed buffer; the driver has
    // already re-armed the channel on the other one.
    Adc::start([](std::span<std::uint16_t> completed, std::size_t firstSlot) {
        onBuffer(completed, firstSlot);
    });

    HW::Every<Clock> log{logPeriod, Clock::now() + logPeriod};
    std::uint32_t    seen = 0;

    while(true) {
        if(log.due()) {
            apply(toggle(HW::Pin::led{}));

            if(auto const s = latest()) {
                UC_LOG_I(
                  "buffer #{} ({} since last line, {} overruns): min {:.3f} V max {:.3f} V "
                  "mean {:.3f} V, peak-to-peak {:.3f} V, AC rms {:.4f} V",
                  s->sequence,
                  s->sequence - seen,
                  Adc::overruns(),
                  volts(s->min),
                  volts(s->max),
                  volts(s->mean),
                  volts(static_cast<std::uint16_t>(s->max - s->min)),
                  volts(s->rmsAc));
                seen = s->sequence;
            } else if(s.error() == NoStats::noBufferYet) {
                UC_LOG_W("no buffer yet");
            } else {
                UC_LOG_W("gave up after {} torn copies", latestAttempts);
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
