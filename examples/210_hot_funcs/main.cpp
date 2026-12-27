// 210_hot_funcs: [[KVASIR_HOT_FUNC]], [[KVASIR_WARM_FUNC]] and the image's options HOT_FUNCS and WARM_FUNCS (Kvasir_SDK
// kvasir/Util/attributes.hpp, target_configure_kvasir). This image is built with both set to ram (its add_example
// line): a marked function is copied from flash with .data at boot and runs from SRAM, while its unmarked twin stays in
// flash and runs through the XIP cache. RP2350 only: the cycle counter and the XIP cache's counters
// (chip/rp_common/Xip.hpp). Judges itself: HOT|DONE|ok=..|fail=..
//
// What it shows
//   - placement: the marked function lies in SRAM, its twin in the flash window
//   - a cold call: right after 32 KiB of flash data were read through the cached window (twice the 16 KiB XIP cache,
//     RP2350 datasheet 4.4.1), none of the twin's code is cached any more, as in a main loop larger than the cache.
//     The twin then misses once per 8-byte line of its code; the marked function makes no XIP access at all
//   - a warm call: called again at once, the twin finds its lines in the cache, the two cost about the same
//   - WARM_FUNCS: the second mark, for the small functions a hot one calls. With WARM_FUNCS ram they lie in SRAM too and
//     a cold call of one makes no XIP access; without it they would stay in flash whatever HOT_FUNCS says
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/Xip.hpp>
#include <chrono>
#include <cortex_common/Debug.hpp>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {

// SRAM in the RP2350's address map (datasheet 2.2: SRAM_BASE, SRAM_END)
constexpr std::uint32_t sramBase = 0x2000'0000U;
constexpr std::uint32_t sramEnd  = 0x2008'2000U;

// CRC-16 of 16 bytes, bit by bit and unrolled into straight-line code: 128 steps, about 1 KiB of code that runs once
// per call, the shape of a protocol layer's receive function. A loop would hit its own lines after its first pass.
constexpr std::size_t inputBytes = 16;
using Input                      = std::array<std::uint8_t, inputBytes>;

// The input as a plain pointer: in the sanitize image libc++'s hardened std::array::operator[] is a call into flash.
template<std::uint16_t Poly,
         std::size_t   I>
[[gnu::always_inline]] constexpr std::uint16_t crcBit(std::uint8_t const* in,
                                                      std::uint16_t       crc) {
    if constexpr(I % 8 == 0) { crc = static_cast<std::uint16_t>(crc ^ (in[I / 8] << 8U)); }
    return (crc & 0x8000U) != 0 ? static_cast<std::uint16_t>((crc << 1U) ^ Poly)
                                : static_cast<std::uint16_t>(crc << 1U);
}

template<std::uint16_t Poly,
         std::size_t... I>
[[gnu::always_inline]] constexpr std::uint16_t crcSteps(std::uint8_t const* in,
                                                        std::index_sequence<I...>) {
    std::uint16_t crc = 0xFFFF;
    ((crc = crcBit<Poly, I>(in, crc)), ...);
    return crc;
}

template<std::uint16_t Poly>
constexpr std::uint16_t crc16(std::uint8_t const* in) {
    return crcSteps<Poly>(in, std::make_index_sequence<inputBytes * 8>{});
}

constexpr std::uint16_t polyHot = 0x1021;   // CCITT
constexpr std::uint16_t polyFlash
  = 0x8005;   // IBM: the twin differs, or the link's --icf=all would fold the two

// Marked: with HOT_FUNCS ram it runs from SRAM. gnu::noinline, so each one is a call of its own.
[[KVASIR_HOT_FUNC,
  gnu::noinline]] std::uint16_t
crcHot(std::uint8_t const* in) {
    return crc16<polyHot>(in);
}

// Marked as one that a hot function calls: with WARM_FUNCS ram it runs from SRAM as well.
constexpr std::uint16_t polyWarm = 0x3D65;   // DNP

[[KVASIR_WARM_FUNC,
  gnu::noinline]] std::uint16_t
crcWarm(std::uint8_t const* in) {
    return crc16<polyWarm>(in);
}

// The twin, unmarked: it runs from flash whatever HOT_FUNCS says.
[[gnu::noinline]] std::uint16_t crcFlash(std::uint8_t const* in) { return crc16<polyFlash>(in); }

constexpr Input         input{0x31,
                              0x32,
                              0x33,
                              0x34,
                              0x35,
                              0x36,
                              0x37,
                              0x38,
                              0x39,
                              0x41,
                              0x42,
                              0x43,
                              0x44,
                              0x45,
                              0x46,
                              0x47};
constexpr std::uint16_t hotWants   = crc16<polyHot>(input.data());
constexpr std::uint16_t flashWants = crc16<polyFlash>(input.data());
constexpr std::uint16_t warmWants  = crc16<polyWarm>(input.data());
static_assert(hotWants != flashWants,
              "two polynomials, two results");

// 32 KiB of constant data in flash (.rodata): read through the cached window, it replaces every line of the cache
constexpr std::size_t evictBytes = 32 * 1024;
constexpr std::size_t cacheBytes = 16 * 1024;   // RP2350 datasheet 4.4.1: 2048 lines of 8 bytes
static_assert(evictBytes >= 2 * cacheBytes,
              "twice the cache: every line is replaced");
constexpr auto evictTable = [] {
    std::array<std::uint32_t, evictBytes / sizeof(std::uint32_t)> t{};
    for(std::size_t i = 0; i < t.size(); ++i) {
        t[i] = static_cast<std::uint32_t>(i) * 2'654'435'761U;
    }
    return t;
}();

std::uint32_t evictCache() {
    auto const* words = evictTable.data();
    asm volatile(""
                 : "+r"(words));   // read the table at run time; its sum is known at compile time
    std::uint32_t sum = 0;
    for(std::size_t i = 0; i < evictTable.size(); i += 2) {
        sum += words[i];
    }   // one word per 8-byte line
    return sum;
}

struct Call {
    std::uint16_t         result{};
    std::uint32_t         cycles{};
    Kvasir::Xip::Counters xip{};
};

// One call between two cycle counts, the XIP counters cleared before it. Marked as well, so that with HOT_FUNCS ram
// the counters see the measured call alone, not this function's own fetches.
template<std::uint16_t (*F)(std::uint8_t const*)>
[[KVASIR_HOT_FUNC,
  gnu::noinline]] Call
measure(std::uint8_t const* in) {
    Kvasir::Xip::resetCounters();
    auto const start  = Kvasir::Core::Debug::cycleCount();
    auto const result = F(in);
    auto const cycles = Kvasir::Core::Debug::cycleCount() - start;
    return {result, cycles, Kvasir::Xip::counters()};
}

struct Verdict {
    std::uint32_t ok{};
    std::uint32_t fail{};

    void judge(bool             pass,
               std::string_view what) {
        if(pass) {
            ++ok;
        } else {
            ++fail;
            UC_LOG_E("HOT|FAIL|{}", what);
        }
    }
};

Verdict verdict{};

std::uint32_t addressOf(std::uint16_t (*f)(std::uint8_t const*)) {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(f))
         & ~1U;   // the Thumb bit off
}

void logCall(std::string_view what,
             Call const&      call) {
    UC_LOG_I("HOT|{}|{} cycles|{} XIP accesses, {} misses|crc {:#06x}",
             what,
             call.cycles,
             call.xip.accesses,
             call.xip.accesses - call.xip.hits,
             call.result);
}

}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "HOT|START|210_hot_funcs: [[KVASIR_HOT_FUNC]] and [[KVASIR_WARM_FUNC]] in an image built "
      "with "
      "HOT_FUNCS ram and WARM_FUNCS ram");
    Kvasir::Core::Debug::enableCycleCounter();

    auto const hotAt   = addressOf(&crcHot);
    auto const warmAt  = addressOf(&crcWarm);
    auto const flashAt = addressOf(&crcFlash);
    UC_LOG_I("HOT|PLACE|crcHot at {:#010x}|crcWarm at {:#010x}|crcFlash at {:#010x}",
             hotAt,
             warmAt,
             flashAt);
    verdict.judge(hotAt >= sramBase && hotAt < sramEnd, "the marked function runs from SRAM");
    verdict.judge(warmAt >= sramBase && warmAt < sramEnd, "the warm function runs from SRAM");
    verdict.judge(flashAt >= Kvasir::Flash::xipBase
                    && flashAt < Kvasir::Flash::xipBase + HW::Board::flashBytes,
                  "its twin runs from flash");

    Input               data  = input;
    std::uint8_t const* bytes = data.data();
    asm volatile("" : "+r"(bytes) : : "memory");   // the input is known only at run time

    std::uint32_t evicted = evictCache();
    auto const    coldHot = measure<&crcHot>(bytes);
    evicted += evictCache();
    auto const coldWarm = measure<&crcWarm>(bytes);
    evicted += evictCache();
    auto const coldFlash = measure<&crcFlash>(bytes);
    auto const warmFlash = measure<&crcFlash>(bytes);
    auto const warmHot   = measure<&crcHot>(bytes);
    UC_LOG_I("HOT|EVICT|{} KiB of flash read before each cold call (sum {:#010x})",
             evictBytes / 1024,
             evicted);
    logCall("COLD|crcHot", coldHot);
    logCall("COLD|crcWarm", coldWarm);
    logCall("COLD|crcFlash", coldFlash);
    logCall("WARM|crcHot", warmHot);
    logCall("WARM|crcFlash", warmFlash);

    verdict.judge(coldHot.result == hotWants && warmHot.result == hotWants, "crcHot's result");
    verdict.judge(coldWarm.result == warmWants && coldWarm.xip.accesses == 0,
                  "crcWarm's result, and it fetches nothing over XIP");
    verdict.judge(coldFlash.result == flashWants && warmFlash.result == flashWants,
                  "crcFlash's result");
    verdict.judge(coldHot.xip.accesses == 0 && warmHot.xip.accesses == 0,
                  "the marked function fetches nothing over XIP");
    verdict.judge(coldFlash.xip.accesses > coldFlash.xip.hits,
                  "the cold twin misses the XIP cache");
    // Not all of them: what main() itself fetches between the two calls may take a few lines of the twin's, by where the
    // link put both.
    verdict.judge((warmFlash.xip.accesses - warmFlash.xip.hits) * 10
                    < coldFlash.xip.accesses - coldFlash.xip.hits,
                  "the warm twin finds its lines in the cache");
    verdict.judge(coldFlash.cycles > 2 * coldHot.cycles,
                  "cold, the twin costs more than twice the marked function");

    UC_LOG_I("HOT|DONE|ok={}|fail={}", verdict.ok, verdict.fail);

    HW::Every<Clock> blink{500ms, Clock::now()};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
