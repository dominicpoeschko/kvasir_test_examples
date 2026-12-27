// 41_trng: the RP2350's true random number generator. Every 10 s it draws a few numbers,
// then takes 32768 and counts how evenly they fall into 32 bins; the distribution is the
// sanity check pico-examples' system/rand makes.
//
// What it shows
//   - Kvasir::Trng::Trng<> (chip/rp_common/Trng.hpp): the block as a Startup-list entry
//     (reset release, sample rate, the check bypasses), fill() for one 192-bit fill of
//     the entropy register, next32() / next64() from a cached fill
//   - the checked samples (rawSamples = false, the config below): the block's von Neumann
//     decorrelator and its statistical checks on, the driver's sample count (250 rng_clk
//     cycles): uniform words, a fill in about 1.3 ms; a run the checks reject stops the
//     generator, and the driver restarts it (Trng::restarts() counts them)
//   - the raw samples (rawSamples = true) are fast (a fill in a few microseconds) but NOT
//     uniform - neighbouring bits correlate, the bins below would spread 0..400 %; they are
//     for a hash: the network examples stir them through Kvasir::Net::EntropyPool (common/Entropy.hpp)
//   - the bin count is a power of two, asserted: the modulo of a 32-bit draw is then
//     unbiased, which it would not be for, say, 30 bins
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chip/rp_common/Trng.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <limits>
#include <string_view>

using namespace std::chrono_literals;

namespace HW {
struct TrngConfig {
    static constexpr bool rawSamples = false;   // true: raw ring-oscillator bits, for a hash only
};
}   // namespace HW

using Clock = HW::SystickClock;
using Trng  = Kvasir::Trng::Trng<HW::TrngConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Trng>;

namespace {
constexpr std::uint32_t draws  = 32'768;
constexpr std::size_t   bins   = 32;
constexpr auto          period = 10s;

// `next32() % Bins` is only unbiased when Bins divides 2^32.
static_assert(std::has_single_bit(bins),
              "Bins must be a power of two");
static_assert(draws % bins == 0,
              "the expected count per bin is a whole number");

// The fill line below spells out six words.
static_assert(Trng::wordsPerFill == 6,
              "the log line lists six words per fill");

// A fill's width in bits, from the word type fill() returns rather than a literal 32.
using FillWord             = decltype(Trng::fill())::value_type::value_type;
constexpr auto bitsPerWord = std::numeric_limits<FillWord>::digits;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("41_trng: TRNG, {} samples, {} bit fills, a round every {}",
             HW::TrngConfig::rawSamples ? std::string_view{"raw"} : std::string_view{"checked"},
             Trng::wordsPerFill * bitsPerWord,
             period);

    HW::Every<Clock> tick{period};

    while(true) {
        if(tick.due()) {
            apply(set(HW::Pin::led{}));

            auto const r32 = Trng::next32();
            auto const r64 = Trng::next64();
            UC_LOG_I("random 32 bits {:#010x}, 64 bits {:#018x}", r32, r64);

            // A fill, timed: six words.
            auto const t0   = Clock::now();
            auto const fill = Trng::fill();
            auto const fillTime
              = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
            if(fill) {
                auto const& words = *fill;
                UC_LOG_I("one fill in {}: {:#010x} {:#010x} {:#010x} {:#010x} {:#010x} {:#010x}",
                         fillTime,
                         words[0],
                         words[1],
                         words[2],
                         words[3],
                         words[4],
                         words[5]);
            } else {
                // a generator that gives nothing: the next round tries again
                UC_LOG_W("no fill in {}: {}", fillTime, fill.error());
            }

            // The distribution over the bins. Raw samples are not uniform enough for a
            // cryptographic use without conditioning, but the bins should be within a few
            // percent of each other.
            std::array<std::uint32_t, bins> count{};
            auto const                      t1 = Clock::now();
            for(std::uint32_t i = 0; i < draws; ++i) { ++count[Trng::next32() % bins]; }
            auto const drawTime
              = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t1);
            auto const [smallest, biggest] = std::ranges::minmax(count);
            constexpr auto expected        = draws / bins;
            UC_LOG_I(
              "{} draws in {} over {} bins: expected {} per bin, smallest {} ({} %), biggest {} "
              "({} %); {} runs restarted so far",
              draws,
              drawTime,
              bins,
              expected,
              smallest,
              smallest * 100U / expected,
              biggest,
              biggest * 100U / expected,
              Trng::restarts());

            apply(clear(HW::Pin::led{}));
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
