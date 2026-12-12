// 12_dma_memcpy: a memory-to-memory DMA transfer with a completion callback, timed against
// std::ranges::copy. The Kvasir take on pico-examples' dma/hello_dma.
//
// What it shows
//   - Kvasir::DMA::DmaBase<Config>: the controller as a Startup-list entry that owns
//     channels and the DMA interrupt line; callbacks run from that interrupt
//   - Dma::start<channel, ChannelConfig>(std::span dest, std::span source, callback): one
//     descriptor for every transfer - `permanent` trigger = run as fast as the bus allows,
//     32-bit words, both addresses incrementing; the count is the source's size and the
//     element width is checked against the transfer size at compile time. It returns
//     [[nodiscard]] bool: false when the destination is too small, so nothing was started
//   - waiting for the callback under a deadline: a DMA that never completes (a wrong
//     trigger, a channel someone else aborted) is a logged round, not a hung loop
//   - Dma::ready<channel>() to poll instead, Dma::abort<channel>() to stop a transfer
//   - abort in flight, checked: once a round the transfer is aborted right after its start,
//     AbortTries times, each followed by a full transfer. abort() waits for CTRL.BUSY as well
//     as CHAN_ABORT, drops the flag a late write raises (RP2040-E13) and stops the channel
//     re-triggering itself (RP2350-E5), so every completion that reaches a callback is the new
//     transfer's own: BUSY already clear, exactly one per transfer, the copy intact
//   - the same start<> call with a peripheral trigger in the ChannelConfig (uart0_tx, spi0_rx, adc ...) is what
//     the UART, SPI, ADC and WS2812 drivers do underneath
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// One channel; a captureless lambda as the callback; the interrupt priority stated (the
// driver's default is 0, the highest).
struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma>;

namespace {
constexpr std::size_t words   = 4096;
constexpr auto        channel = Dma::Channel::ch0;
constexpr auto        period  = 1s;

// The transfer, as one descriptor: as fast as the bus allows (`permanent`), 32-bit words, both
// addresses incrementing. The rest of ChannelConfig (chainTo, ring, sniffer, byte swap) stays off.
constexpr Kvasir::DMA::ChannelConfig copy{.priority       = Dma::Priority::low,
                                          .trigger        = Dma::TriggerSource::permanent,
                                          .size           = Dma::TransferSize::size32,
                                          .incrementRead  = true,
                                          .incrementWrite = true};

// How long the loop waits for the completion callback. The transfer itself is a word per
// bus cycle, tens of microseconds; a deadline a few hundred times that turns a DMA that
// never completes into a logged round instead of a hung loop.
constexpr auto dmaDeadline = 10ms;

// Not locals: 32 KB of buffer against a 4 KB default stack (MIN_STACK_SIZE). Moving them
// would only shift the same bytes from .bss into a raised linker floor.
std::array<std::uint32_t, words> source{};
std::array<std::uint32_t, words> destination{};

// Set by the callback from the DMA interrupt, cleared by the loop before each transfer.
std::atomic<bool> transferDone{false};

// The abort check: how many completions the callbacks saw, and how many of them came while
// the channel was still busy - a completion left over from an aborted transfer.
constexpr std::uint32_t    abortTries = 100;
std::atomic<std::uint32_t> completions{0};
std::atomic<std::uint32_t> premature{0};

// How long `f` takes, as a duration: the unit stays attached to the number all the way
// into the log line.
template<typename F>
std::chrono::microseconds timed(F&& f) {
    auto const t0 = Clock::now();
    f();
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
}

// The DMA round's outcome: the copy verified, the start refused, or the callback late.
enum class DmaOutcome : std::uint8_t { verified, mismatch, notStarted, timedOut };

constexpr std::string_view name(DmaOutcome o) {
    switch(o) {
    case DmaOutcome::verified:   return "verified";
    case DmaOutcome::mismatch:   return "MISMATCH";
    case DmaOutcome::notStarted: return "NOT STARTED";
    case DmaOutcome::timedOut:   return "TIMED OUT";
    }
    std::unreachable();
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("12_dma_memcpy: {} bytes by DMA channel {} vs. std::ranges::copy, every {}",
             sizeof(source),
             std::to_underlying(channel),
             period);

    HW::Every<Clock> tick{period};
    std::uint32_t    round = 0;

    while(true) {
        if(tick.due()) {
            ++round;
            apply(set(HW::Pin::led{}));

            // A different pattern every round, so a stale destination cannot pass.
            std::uint32_t i = 0;
            std::ranges::generate(source, [&] { return (i++) * 2654435761U + round; });
            destination.fill(0);

            // The DMA. The callback runs in the DMA interrupt; `transferDone` is the only
            // thing it touches. The wait here is a busy poll for the sake of the timing -
            // a real application would go on with other work and check the flag later, or
            // poll Dma::ready<Channel>() without any callback. The timer covers the start()
            // call and the wait, which is what the transfer costs the CPU that asked for it;
            // cpuTime below is the copy alone.
            transferDone.store(false, std::memory_order_relaxed);
            auto const t0      = Clock::now();
            bool const started = Dma::start<channel, copy>(
              std::span<std::uint32_t>{destination},
              std::span<std::uint32_t>{source},
              [] { transferDone.store(true, std::memory_order_release); });
            auto const deadline = t0 + dmaDeadline;
            while(started && !transferDone.load(std::memory_order_acquire)
                  && Clock::now() < deadline)
            {}
            auto const dmaTime
              = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
            auto const dmaOutcome = [&] {
                if(!started) { return DmaOutcome::notStarted; }
                if(!transferDone.load(std::memory_order_acquire)) {
                    // Leave the channel restartable for the next round; false means the
                    // abort never drained and the channel is still not safe to restart.
                    if(!Dma::abort<channel>()) {
                        UC_LOG_E("channel {} did not drain", std::to_underlying(channel));
                    }
                    return DmaOutcome::timedOut;
                }
                return destination == source ? DmaOutcome::verified : DmaOutcome::mismatch;
            }();

            // The CPU, for comparison.
            destination.fill(0);
            auto const cpuTime = timed([] { std::ranges::copy(source, destination.begin()); });
            bool const cpuOk   = destination == source;

            UC_LOG_I(
              "round {}: DMA {} from start() to the callback ({}), std::ranges::copy {} ({})",
              round,
              dmaTime,
              name(dmaOutcome),
              cpuTime,
              cpuOk ? "verified" : "MISMATCH");

            // Abort in flight, then a full transfer each time.
            std::uint32_t undrained = 0;
            std::uint32_t corrupt   = 0;
            completions.store(0, std::memory_order_relaxed);
            premature.store(0, std::memory_order_relaxed);
            for(std::uint32_t k = 0; k < abortTries; ++k) {
                static_cast<void>(Dma::start<channel, copy>(std::span<std::uint32_t>{destination},
                                                            std::span<std::uint32_t>{source},
                                                            [] { premature.fetch_add(1); }));
                if(!Dma::abort<channel>()) { ++undrained; }
                destination.fill(0);
                transferDone.store(false, std::memory_order_relaxed);
                static_cast<void>(
                  Dma::start<channel, copy>(std::span<std::uint32_t>{destination},
                                            std::span<std::uint32_t>{source},
                                            [] {
                                                if(!Dma::ready<channel>()) {
                                                    premature.fetch_add(1);
                                                }
                                                completions.fetch_add(1);
                                                transferDone.store(true, std::memory_order_release);
                                            }));
                auto const until = Clock::now() + dmaDeadline;
                while(!transferDone.load(std::memory_order_acquire) && Clock::now() < until) {}
                if(destination != source) { ++corrupt; }
            }
            auto const seen  = completions.load(std::memory_order_relaxed);
            auto const early = premature.load(std::memory_order_relaxed);
            bool const clean = undrained == 0 && corrupt == 0 && early == 0 && seen == abortTries;
            UC_LOG_I(
              "round {}: {} aborts in flight: {} completions for {} restarts, {} early, {} "
              "undrained, {} corrupt, {}",
              round,
              abortTries,
              seen,
              abortTries,
              early,
              undrained,
              corrupt,
              clean ? std::string_view{"clean"} : std::string_view{"FAILED"});

            apply(clear(HW::Pin::led{}));
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
