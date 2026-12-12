// 69_flash_xip_perf: what the XIP cache does for code and data in flash. Once a second the
// cache's hit and access counters are read around two pieces of work - a walk over a
// table as big as the cache and the same walk over a slice of it that fits - and 4 KB of
// the table is copied out two ways: by the CPU (through the cache) and by the XIP
// streaming FIFO into a DMA channel, which bypasses the cache; both copies are compared
// against the table itself, which the compiler built. pico-examples' flash/cache_perfctr
// and flash/xip_stream.
//
// What it shows
//   - Kvasir::Xip::counters() / resetCounters() (chip/rp_common/Xip.hpp): CTR_HIT and
//     CTR_ACC, the cache's own statistics, and a hit rate over a loop
//   - Kvasir::Xip::stream<Dma, channel>(flashAddress, into, words, callback): the cache
//     controller fetches a run of words in the background into a FIFO, and the DMA drains
//     it through the auxiliary window (XIP_AUX), so neither the cache nor the core's own
//     fetches are disturbed; the loop waits for it with a deadline, not for ever
//   - the source of the stream is a constexpr table: it lives in flash, its size and
//     alignment are known, and what came back can be checked against a compile-time truth
//     rather than against the other copy alone; a build whose table is not in the XIP
//     window (a RAM-only one) says so and keeps the CPU half only
//   - what the numbers mean, measured: the table is exactly as big as the cache, so a
//     walk over it keeps missing, while the same walk over a 1 KB slice runs at nearly
//     100 % hits after its first pass
#include "Board.hpp"
#include "Periodic.hpp"
#include "kvasir/Util/BusAddress.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chip/rp_common/Xip.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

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
constexpr auto period = 1s;

// The XIP cache (RP2350 datasheet 4.4.1; the RP2040's is the same size).
constexpr std::size_t cacheBytes = 16 * 1024;

// Knuth's multiplicative hash constant, 2^32 / phi: consecutive indices spread over the
// whole 32-bit range, so the walk below lands on a different line each step.
constexpr std::uint32_t knuthMultiplier = 2'654'435'761U;

// A table in flash (.rodata) the work below reads: cold on the first pass, cached after.
// As big as the cache, so a walk with a data-dependent index keeps evicting what it needs.
constexpr auto table = [] {
    std::array<std::uint32_t, cacheBytes / sizeof(std::uint32_t)> t{};
    for(std::size_t i = 0; i < t.size(); ++i) {
        t[i] = static_cast<std::uint32_t>(i) * knuthMultiplier;
    }
    return t;
}();

static_assert(sizeof(table) == cacheBytes,
              "the walk is meant to thrash a cache of this size");
static_assert(std::has_single_bit(table.size()),
              "the index wrap in work() is a mask, not a divide");

// The working set that fits: a 1 KB slice of the same table, walked the same number of
// steps, so the two hit rates differ in the working set alone.
constexpr std::size_t smallWords = 1024 / sizeof(std::uint32_t);
static_assert(std::has_single_bit(smallWords)
                && smallWords * sizeof(std::uint32_t) * 4 <= cacheBytes,
              "the small working set is a mask-sized slice well inside the cache");

// How much of the table the two copies move: one flash sector, one XIP stream.
constexpr std::size_t copyBytes = Kvasir::Flash::sectorSize;
constexpr std::size_t words     = copyBytes / sizeof(std::uint32_t);
static_assert(copyBytes <= sizeof(table),
              HW::msg("the copy is ",
                      copyBytes,
                      " bytes of a ",
                      sizeof(table),
                      " byte table"));

// Not locals: 8 KB of buffer against a 4 KB default stack (MIN_STACK_SIZE).
std::array<std::uint32_t, words> cpuCopy{};
std::array<std::uint32_t, words> dmaCopy{};
std::atomic<bool>                streamDone{false};

// 4 KB by the stream takes tens of microseconds; a completion that has not come after this
// is a stuck channel, not a slow one.
constexpr auto streamTimeout = 100ms;

// Something with a working set of `Set` words: a walk with a data-dependent index over the
// first `Set` entries of the table, Table.size() steps long whatever the set.
template<std::size_t Set>
[[gnu::noinline]] std::uint32_t work(std::uint32_t seed) {
    static_assert(std::has_single_bit(Set) && Set <= table.size());
    std::uint32_t acc = seed;
    for(std::size_t i = 0; i < table.size(); ++i) { acc += table[(acc + i) % Set]; }
    return acc;
}

/// One measured run of work<Set>(): the counters around it, and how long it took.
struct Run {
    std::chrono::microseconds time;
    Kvasir::Xip::Counters     stats;
    std::uint32_t             result;
};

template<std::size_t Set>
Run measure(std::uint32_t seed) {
    Kvasir::Xip::resetCounters();
    auto const t0     = Clock::now();
    auto const result = work<Set>(seed);
    auto const time   = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
    return {time, Kvasir::Xip::counters(), result};
}

/// The stream's source: where the table sits in the XIP window. The address is a run-time
/// fact of the link (a constexpr object has no address at compile time), so this is the
/// one reinterpret_cast, and what it must satisfy is stated next to it.
std::uint32_t tableFlashAddress() { return Kvasir::busAddress(table.data()); }

// The comparison's verdict, only ever logged.
constexpr std::string_view verdict(bool same) {
    return same ? std::string_view{"identical"} : std::string_view{"DIFFER"};
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "69_flash_xip_perf: XIP cache counters and the streaming FIFO; {} byte table at {:#010x}",
      sizeof(table),
      tableFlashAddress());
    {
        auto const boot = Kvasir::Xip::counters();
        UC_LOG_I("since boot: {} hits of {} accesses ({}.{} %)",
                 boot.hits,
                 boot.accesses,
                 boot.hitPermille() / 10,
                 boot.hitPermille() % 10);
    }

    // The stream reads through the XIP window, which is where a .rodata object of this
    // build lives; a RAM-only build would have to stream something else, so it streams
    // nothing and the copy line has the memcpy half only.
    bool const canStream = tableFlashAddress() >= Kvasir::Flash::xipBase;
    if(!canStream) {
        UC_LOG_C("the table is not in flash ({:#010x}): nothing to stream, memcpy only",
                 tableFlashAddress());
    }

    HW::Every<Clock> tick{period};
    std::uint32_t    round = 0;

    // The compile-time truth both copies are held against.
    constexpr auto truth = std::span<std::uint32_t const>{table}.first(words);

    while(true) {
        if(tick.due()) {
            ++round;
            apply(set(HW::Pin::led{}));

            // The counters around one call of each walk: the table is as big as the cache,
            // so the full walk keeps missing; the slice is cached after its first pass.
            auto const big   = measure<table.size()>(round);
            auto const small = measure<smallWords>(round);
            UC_LOG_I("work() over {} bytes: {}, {} hits of {} accesses ({}.{} %), result {:#010x}",
                     sizeof(table),
                     big.time,
                     big.stats.hits,
                     big.stats.accesses,
                     big.stats.hitPermille() / 10,
                     big.stats.hitPermille() % 10,
                     big.result);
            UC_LOG_I("work() over {} bytes: {}, {} hits of {} accesses ({}.{} %), result {:#010x}",
                     smallWords * sizeof(std::uint32_t),
                     small.time,
                     small.stats.hits,
                     small.stats.accesses,
                     small.stats.hitPermille() / 10,
                     small.stats.hitPermille() % 10,
                     small.result);

            // The first 4 KB of the table, two ways.
            auto const t1 = Clock::now();
            std::memcpy(cpuCopy.data(), table.data(), copyBytes);
            auto const cpuTime
              = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t1);
            bool const cpuSame = std::ranges::equal(cpuCopy, truth);

            if(canStream) {
                streamDone.store(false, std::memory_order_relaxed);
                auto const t2 = Clock::now();
                Kvasir::Xip::stream<Dma, Dma::Channel::ch0>(
                  tableFlashAddress(),
                  dmaCopy.data(),
                  words,
                  [] { streamDone.store(true, std::memory_order_release); });
                auto const deadline = t2 + streamTimeout;
                while(!streamDone.load(std::memory_order_acquire) && Clock::now() < deadline) {}
                auto const dmaTime
                  = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t2);
                if(!streamDone.load(std::memory_order_acquire)) {
                    UC_LOG_W(
                      "{} bytes from flash: memcpy {} ({}); the XIP stream did not finish in {}",
                      copyBytes,
                      cpuTime,
                      verdict(cpuSame),
                      streamTimeout);
                } else {
                    bool const dmaSame = std::ranges::equal(dmaCopy, truth);
                    UC_LOG_I("{} bytes from flash: memcpy {} ({}), XIP stream + DMA {} ({})",
                             copyBytes,
                             cpuTime,
                             verdict(cpuSame),
                             dmaTime,
                             verdict(dmaSame));
                }
            } else {
                UC_LOG_I("{} bytes: memcpy {} ({}), no stream",
                         copyBytes,
                         cpuTime,
                         verdict(cpuSame));
            }
            apply(clear(HW::Pin::led{}));
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
