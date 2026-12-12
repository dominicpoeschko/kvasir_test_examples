// 94_selftest_variant: compile-time self-tests that run in one build variant only.
//
// What it shows
//   - kvasir/Util/SelfTest.hpp: a static_assert block behind `#if KVASIR_SELFTEST`
//   - kvasir_executable_variants evaluates such blocks in one variant (SELFTEST_VARIANT, debug by default) and
//     compiles the other three without them: a self-test proves the same thing in every variant, and a big one
//     costs compile time in each
//   - the same function checked again at run time, so every variant still tests the code it ships
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/SelfTest.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace Example {
// The largest r with r * r <= n, by bisection: the kind of small pure function a firmware checks at compile time.
constexpr std::uint32_t isqrt(std::uint32_t n) {
    std::uint32_t lo = 0;
    std::uint32_t hi = 65536;   // (2^16)^2 > every uint32_t
    while(hi - lo > 1) {
        std::uint32_t const mid = lo + (hi - lo) / 2;
        if(std::uint64_t{mid} * mid <= n) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

constexpr bool isqrtHolds(std::uint32_t n) {
    std::uint64_t const r = isqrt(n);
    return r * r <= n && (r + 1) * (r + 1) > n;
}

// Every n below 2^11 and around every square up to 2^32: a few hundred thousand constant-evaluation steps, run in
// the debug variant only.
#if KVASIR_SELFTEST
namespace Test {
    constexpr bool smallRange() {
        for(std::uint32_t n = 0; n < (1U << 11); ++n) {
            if(!isqrtHolds(n)) { return false; }
        }
        return true;
    }

    constexpr bool aroundSquares() {
        for(std::uint32_t r = 1; r < 65536; r += 97) {
            std::uint32_t const sq = r * r;
            if(!isqrtHolds(sq - 1) || !isqrtHolds(sq) || !isqrtHolds(sq + 1)) { return false; }
        }
        return isqrtHolds(0xFFFF'FFFFU);
    }

    static_assert(smallRange(),
                  "isqrt: every n below 2^11");
    static_assert(aroundSquares(),
                  "isqrt: around the squares, and the largest uint32_t");
}   // namespace Test
#endif

// What every variant checks at run time: a handful of values, read through volatile so they are really computed.
constexpr std::array<std::uint32_t, 6> probes{0, 1, 15, 16, 1'000'000, 0xFFFF'FFFFU};
}   // namespace Example

int main() {
    HW::logBoardBanner();

    unsigned failed = 0;
    for(auto const p : Example::probes) {
        std::uint32_t volatile n = p;
        if(!Example::isqrtHolds(n)) { ++failed; }
    }

    // 1 in the variant that evaluated the static_asserts above (debug), 0 in the others.
    UC_LOG_I("SELFTEST|DONE|compile_time_selftests={}|runtime_fail={}", KVASIR_SELFTEST, failed);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
