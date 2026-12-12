// 102_flash_selfcheck: the firmware checks its own flash image (Kvasir::ImageCheck, kvasir/Runtime/ImageCheck.hpp).
// The build writes the image's segments and their CRC-32 into a descriptor (IMAGE_CRC, cmake/tools/
// patch_image_crc.py); a software pass paced by the main loop and a DMA stream pass each compute the CRC and compare.
// Judges itself: IMAGE|DONE|ok=..|fail=..
//
// What it shows
//   - IMAGE_CRC in add_example / kvasir_executable_variants: the descriptor and its post-link patch, nothing more
//   - Kvasir::ImageCheck::Checker<Software<16, Flash::UncachedRead>, EveryTurn<1024>> in the Startup list: one 1 KiB
//     chunk per Hook::MainLoop turn, read through the uncached XIP window
//   - Checker<RpStream<Dma, ch0>> (chip/rp_common/ImageCheck.hpp): the XIP stream FIFO into the DMA's CRC sniffer,
//     a whole pass with runPass(), no CPU per byte
//   - both equal the descriptor's CRC; the printer's "build" number (the same segments with the descriptor's own
//     bytes) computed here too, IMAGE|PRINTER|build=..., to compare with its "firmware matches" line
//   - the hook MismatchReaction (OnMismatch::Call here; Log by default, Panic in a field image) and, with
//     KVASIR_IMAGE_CRC_TEST (debug, sanitize), Test::corruptNextPass(): one flipped byte is a corrupt pass, the next
//     one is clean
//   - the uncached reads leave the XIP cache alone: its access counter grows by at least a word per word in a pass
//     through the cached window, and not by that through the uncached one
//   - the default OnMismatch::Log is not a fatal path: its error line neither starts the fatal path (a counting
//     Panic::FatalStartReaction stays at 0) nor puts the log into panic mode
#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/ImageCheck.hpp>
#include <chip/rp_common/Xip.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/Runtime/ImageCheck.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Crc.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// One channel for the stream; the backend polls BUSY, no callback storage.
struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 0;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

namespace IC = Kvasir::ImageCheck;

namespace {
struct Collect {
    static inline std::uint32_t calls = 0;
#if defined(KVASIR_IMAGE_CRC_TEST) && KVASIR_IMAGE_CRC_TEST
    static inline std::uint32_t got = 0;
#endif

    static void mismatch(std::uint32_t g,
                         std::uint32_t want) {
        calls = calls + 1;
#if defined(KVASIR_IMAGE_CRC_TEST) && KVASIR_IMAGE_CRC_TEST
        got = g;
#endif
        UC_LOG_I("IMAGE|MISMATCH|got=0x{:08x}|want=0x{:08x}", g, want);
    }
};
}   // namespace

template<>
struct Kvasir::ImageCheck::MismatchReaction<Kvasir::Tag::User> {
    using type = IC::OnMismatch::Call<&Collect::mismatch>;
};

namespace {
// what Panic::beginFatal() runs first: here only a count (register writes or RAM writes only, any context)
struct FatalStarts {
    static inline std::uint32_t count = 0;

    static void operator()() { count = count + 1; }
};
}   // namespace

template<>
struct Kvasir::Panic::FatalStartReaction<Kvasir::Tag::User> {
    using type = FatalStarts;
};

using SoftwareCheck
  = IC::Checker<IC::Software<16, Kvasir::Flash::UncachedRead>, IC::EveryTurn<1024>>;
using StreamCheck = IC::Checker<IC::RpStream<Dma, Dma::Channel::ch0>>;
// the same software backend through the cached window, for the cache comparison
using CachedCheck = IC::Checker<IC::Software<16>, IC::EveryTurn<1024>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         SoftwareCheck>;

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("IMAGE|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

template<typename F>
std::chrono::microseconds timed(F&& f) {
    auto const start = Clock::now();
    f();
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start);
}

// The printer's number: zlib's CRC-32 chained over the hex's records in address order, the descriptor's 76 bytes
// included (they are flashed like the rest). The descriptor sits between two of its own segments.
std::uint32_t printerBuild(IC::Descriptor const volatile& d) {
    auto const descriptorAt = reinterpret_cast<std::uintptr_t>(&d);
    auto       crc          = Kvasir::Crc::Crc32{};
    auto const add          = [&](std::uintptr_t a, std::size_t n) {
        for(std::size_t i = 0; i != n; ++i) {
            crc.update(std::byte{Kvasir::Memory::load<std::uint8_t>(
              Kvasir::Flash::uncached(static_cast<std::uint32_t>(a + i)))});
        }
    };
    bool descriptorDone = false;
    for(std::uint32_t i = 0; i != d.count; ++i) {
        std::uintptr_t const a = d.segments[i].address;
        if(!descriptorDone && a > descriptorAt) {
            add(descriptorAt, sizeof(IC::Descriptor));
            descriptorDone = true;
        }
        add(a, d.segments[i].length);
    }
    if(!descriptorDone) { add(descriptorAt, sizeof(IC::Descriptor)); }
    return crc.finish();
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    auto const&         d     = SoftwareCheck::descriptor();
    std::uint32_t const want  = d.crc;
    std::uint32_t       bytes = 0;
    for(std::uint32_t i = 0; i != d.count; ++i) { bytes += d.segments[i].length; }
    UC_LOG_I("IMAGE|DESCRIPTOR|segments={}|bytes={}|crc=0x{:08x}",
             static_cast<std::uint32_t>(d.count),
             bytes,
             want);
    for(std::uint32_t i = 0; i != d.count; ++i) {
        UC_LOG_I("IMAGE|SEGMENT|{}|0x{:08x}|{}",
                 i,
                 static_cast<std::uint32_t>(d.segments[i].address),
                 static_cast<std::uint32_t>(d.segments[i].length));
    }
    judge(d.magic == IC::Descriptor::magicValue && d.count >= 1,
          "the build patched the descriptor");

    // 1. the software checker from the Startup list: a pass is one chunk per main-loop turn
    std::uint32_t turns  = 0;
    auto const    swTime = timed([&] {
        while(SoftwareCheck::passes() == 0 && turns < 10'000) {
            Startup::run<Kvasir::Hook::MainLoop>();
            ++turns;
        }
    });
    UC_LOG_I("IMAGE|PASS|software|crc=0x{:08x}|{}|turns={}",
             SoftwareCheck::lastCrc(),
             swTime,
             turns);
    judge(SoftwareCheck::lastResult() == IC::Result::ok && turns == (bytes + 1023) / 1024,
          "software pass, one 1 KiB chunk a turn, equals the descriptor");

    // 2. the stream: XIP stream FIFO -> DMA -> sniffer
    IC::Result streamResult{};
    auto const streamTime = timed([&] { streamResult = StreamCheck::runPass(); });
    UC_LOG_I("IMAGE|PASS|stream|crc=0x{:08x}|{}|dropped={}",
             StreamCheck::lastCrc(),
             streamTime,
             StreamCheck::dropped());
    judge(streamResult == IC::Result::ok && StreamCheck::lastCrc() == want,
          "stream pass equals the descriptor");

    // 3. the printer's number for this image
    UC_LOG_I("IMAGE|PRINTER|build={:08x}", printerBuild(d));

    // 4. one flipped byte (KVASIR_IMAGE_CRC_TEST): corrupt once, then clean
#if defined(KVASIR_IMAGE_CRC_TEST) && KVASIR_IMAGE_CRC_TEST
    auto const callsBefore = Collect::calls;
    IC::Test::corruptNextPass(d.segments[0].address + d.segments[0].length / 2);
    auto const corrupt = SoftwareCheck::runPass();
    judge(corrupt == IC::Result::corrupt && Collect::calls == callsBefore + 1
            && Collect::got != want && Collect::got == SoftwareCheck::lastCrc(),
          "a flipped byte: corrupt, the policy called once with the computed CRC");
    judge(SoftwareCheck::runPass() == IC::Result::ok && Collect::calls == callsBefore + 1,
          "the next pass is clean again");
#else
    UC_LOG_I("IMAGE|SKIP|corruption check: built without KVASIR_IMAGE_CRC_TEST");
#endif

    // 4b. the default policy's line (an error "image corrupt" line here, on purpose) does not start a fatal path
    auto const startsBefore = FatalStarts::count;
    IC::OnMismatch::Log::mismatch(want ^ 1U, want);
    judge(FatalStarts::count == startsBefore,
          "the default Log policy's line does not start a fatal path");

    // 5. the XIP cache: a pass through the cached window counts an access per word at least, the uncached one not
    Kvasir::Xip::resetCounters();
    (void)CachedCheck::runPass();
    auto const cached = Kvasir::Xip::counters();
    Kvasir::Xip::resetCounters();
    (void)SoftwareCheck::runPass();
    auto const uncached = Kvasir::Xip::counters();
    UC_LOG_I("IMAGE|CACHE|cached_pass_accesses={}|uncached_pass_accesses={}|words={}",
             cached.accesses,
             uncached.accesses,
             bytes / 4);
    judge(CachedCheck::lastResult() == IC::Result::ok
            && cached.accesses >= uncached.accesses + bytes / 4,
          "the uncached window leaves the XIP cache alone");

    UC_LOG_I("IMAGE|DONE|ok={}|fail={}", ok, fail);
    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
