// 65_sha256: the RP2350's SHA-256 block. At boot two FIPS test vectors are hashed and
// checked against their known digests, and the block is shown to have one user at a time;
// then, once a second, 64 KB of the firmware image (from flash, through the XIP cache) is
// hashed three times: in software, by the CPU feeding the block, and by a DMA channel
// paced by the block's request line. pico-examples' sha/sha256. RP2350_ONLY.
//
// What it shows
//   - Kvasir::Sha256::Sha256<> (chip/rp_common/Sha256.hpp) in the Startup list and its
//     Engine: start() / update() / finish() over the accelerator, which does the
//     compression but not the padding; hash() for one call. A digest is a std::optional:
//     there is none when the block was not to be had
//   - one user at a time: an engine holds boot lock 0 from start() to finish(). A second
//     engine started meanwhile has no digest, Bootrom::getPartitionTableInfo() - the boot
//     ROM hashes on the same block - answers Bootrom::lockRequired instead of running over
//     the hash, and the first engine's digest is right all the same
//   - Engine::updateDma<Dma, channel>(bytes, callback): the DMA channel with the SHA256
//     TREQ writes 32-bit words into WDATA as fast as the block takes them; the engine
//     hashes the last partial block by CPU and finish() pads; the loop waits for the
//     completion with a deadline, not for ever. Behind whole blocks taken by the CPU the
//     rest still goes by DMA; with a partial block waiting the DMA cannot start: the CPU
//     takes the data, the digest is the same
//   - Engine::abortDma<Dma, channel>(): the way out when the callback does not come. The
//     channel is stopped and finish() has no digest, but gives the block back: without it
//     the engine would keep boot lock 0, and nobody would hash again
//     A transfer a DMA bus error cuts short ends by itself: the callback runs, finish() has no
//     digest (not provoked here; chip_rp_common tests/sha256_driver_test.cpp)
//   - Kvasir::Picobin::Sha256 (chip/PicobinReader.hpp), the same hash in software, and
//     Picobin::HashEngine, the concept both satisfy: 199_tbyb_ab_update seals and walks an
//     image with either
//   - the numbers: what the block saves over software, and that the DMA form is about the
//     CPU being free, not about speed
//   - the known digests parsed from hex by a consteval function into an optional, with a
//     static_assert that names the vector when the parse fails: a typo in a vector is a
//     build error; the first word of a digest through std::byteswap(std::bit_cast(...))
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <atomic>
#include <bit>
#include <chip/PicobinReader.hpp>
#include <chip/rp_common/BootInfo.hpp>
#include <chip/rp_common/Sha256.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using Sha   = Kvasir::Sha256::Sha256<>;

struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 8;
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
                                         Dma,
                                         Sha>;

namespace {
// A digest from its 64 hex digits, or nothing for a string of the wrong length or with a
// character that is not a hex digit. consteval, so it only ever runs at compile time, and
// the static_assert on each vector below turns a nullopt into a build error that names it.
consteval std::optional<Kvasir::Sha256::Digest> parseHex(std::string_view hex) {
    Kvasir::Sha256::Digest d{};
    if(hex.size() != 2 * d.size()) { return std::nullopt; }
    constexpr std::string_view digits = "0123456789abcdef";
    for(std::size_t i = 0; i < d.size(); ++i) {
        auto const hi = digits.find(hex[2 * i]);
        auto const lo = digits.find(hex[2 * i + 1]);
        if(hi == std::string_view::npos || lo == std::string_view::npos) { return std::nullopt; }
        d[i] = static_cast<std::byte>((hi << 4) | lo);
    }
    return d;
}

static_assert(!parseHex("ba7816bf").has_value(),
              "a short string is not a digest");
static_assert(
  !parseHex("xa7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad").has_value(),
  "a non-hex character is not a digest");

// The first four bytes of a digest as the big-endian word a hex dump starts with.
constexpr std::uint32_t word0(Kvasir::Sha256::Digest const& d) {
    return std::byteswap(std::bit_cast<std::array<std::uint32_t, 8>>(d)[0]);
}

// FIPS 180-4 test vectors.
constexpr std::string_view abc = "abc";
constexpr auto             abcParsed
  = parseHex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
static_assert(abcParsed.has_value(),
              "the digest of \"abc\" did not parse");
constexpr auto abcSum = *abcParsed;

constexpr std::string_view abcd = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
constexpr auto             abcdParsed
  = parseHex("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
static_assert(abcdParsed.has_value(),
              "the digest of the 56-byte vector did not parse");
constexpr auto abcdSum = *abcdParsed;

static_assert(word0(abcSum) == 0xba7816bfU && word0(abcdSum) == 0x248d6a61U);

std::span<std::byte const> bytesOf(std::string_view s) {
    return std::as_bytes(std::span{s.data(), s.size()});
}

// The first 64 KB of the image: flash through XIP, from the chip package's XIP base, as a
// self-check would read it. The board's flash has to be at least that big.
constexpr std::size_t imageBytes = 64 * 1024;
static_assert(imageBytes <= HW::Board::flashBytes,
              HW::msg("the self-check reads ",
                      imageBytes,
                      " bytes of a ",
                      HW::Board::flashBytes,
                      " byte flash"));

std::span<std::byte const> imageStart() {
    return {reinterpret_cast<std::byte const*>(Kvasir::Flash::xipBase), imageBytes};
}

constexpr auto period = 1s;

// The block takes ~20 cycles per word, so 64 KB is ~2.5 ms of DMA; a completion that has
// not come after this is a stuck channel, not a slow one.
constexpr auto dmaTimeout = 100ms;

// The software hash and the block's, for the same code (a picobin seal or walk).
static_assert(Kvasir::Picobin::HashEngine<Kvasir::Picobin::Sha256>
              && Kvasir::Picobin::HashEngine<Sha::Engine>);

template<Kvasir::Picobin::HashEngine Engine>
std::optional<Kvasir::Sha256::Digest> hashWith(Engine&                    sha,
                                               std::span<std::byte const> bytes) {
    sha.start();
    sha.update(bytes);
    return sha.finish();
}

std::string_view verdict(bool good) { return good ? "ok" : "FAIL"; }

// The word a log line shows of a digest that may be missing.
std::uint32_t word0(std::optional<Kvasir::Sha256::Digest> const& d) { return d ? word0(*d) : 0U; }

// "abc" hashed in two pieces, with another engine and a boot ROM call that hashes trying for the block in between.
void oneUserAtATime() {
    auto const  message = bytesOf(abc);
    Sha::Engine first{};
    first.start();
    first.update(message.first(1));

    bool const secondRefused = !Sha::hash(message).has_value();

    std::array<std::uint32_t, 4> words{};
    auto const rom = Kvasir::Bootrom::getPartitionTableInfo(words.data(),
                                                            words.size(),
                                                            Kvasir::Bootrom::PtInfoFlags::ptInfo);
    first.update(message.subspan(1));
    bool const firstRight = first.finish() == abcSum;

    auto const romAfter
      = Kvasir::Bootrom::getPartitionTableInfo(words.data(),
                                               words.size(),
                                               Kvasir::Bootrom::PtInfoFlags::ptInfo);
    UC_LOG_I(
      "one user at a time: a second engine has no digest {}, the boot ROM is not called {}, the "
      "first digest is right {}, the boot ROM answers again {}",
      verdict(secondRefused),
      verdict(rom == Kvasir::Bootrom::lockRequired),
      verdict(firstRight),
      verdict(romAfter != Kvasir::Bootrom::lockRequired));
}

// Waits for an updateDma()'s callback. One that does not come in time is given up: finish() may be called in either
// case, and gives the block back.
bool ended(Sha::Engine&             sha,
           std::atomic<bool> const& done) {
    auto const deadline = Clock::now() + dmaTimeout;
    while(!done.load(std::memory_order_acquire) && Clock::now() < deadline) {}
    if(done.load(std::memory_order_acquire)) { return true; }
    bool const stopped = sha.abortDma<Dma, Dma::Channel::ch0>();
    UC_LOG_W("DMA hash not complete after {}: given up, the channel stopped {}",
             dmaTimeout,
             verdict(stopped));
    return false;
}

// updateDma() behind `before` bytes the CPU took. A partial block waiting: the CPU takes the rest too, and the callback
// runs before the call returns. Whole blocks: the rest goes by DMA.
void dmaBehind(std::size_t before) {
    auto const        image = imageStart();
    std::atomic<bool> done{false};
    Sha::Engine       sha{};
    sha.start();
    sha.update(image.first(before));
    sha.updateDma<Dma, Dma::Channel::ch0>(image.subspan(before),
                                          [&done] { done.store(true, std::memory_order_release); });
    bool const byCpu  = done.load(std::memory_order_acquire);
    bool const inTime = ended(sha, done);
    auto const digest = sha.finish();
    UC_LOG_I("updateDma behind {} bytes: by the {}, in time {}, the digest {}",
             before,
             byCpu ? std::string_view{"CPU"} : std::string_view{"DMA"},
             verdict(inTime),
             verdict(digest.has_value() && digest == Sha::hash(image)));
}

// An updateDma() given up at once, as after a timeout: no digest, and the block is free for the next hash.
void dmaGivenUp() {
    Sha::Engine sha{};
    sha.start();
    sha.updateDma<Dma, Dma::Channel::ch0>(imageStart(), [] {});
    bool const stopped = sha.abortDma<Dma, Dma::Channel::ch0>();
    bool const none    = !sha.finish().has_value();
    UC_LOG_I("updateDma given up: the channel stopped {}, no digest {}, the next hash is right {}",
             verdict(stopped),
             verdict(none),
             verdict(Sha::hash(bytesOf(abc)) == abcSum));
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "65_sha256: the SHA-256 block, FIPS vectors then {} KB of the image in software, by CPU and "
      "by DMA",
      imageBytes / 1024);

    {
        auto const a = Sha::hash(bytesOf(abc));
        auto const b = Sha::hash(bytesOf(abcd));
        UC_LOG_I("\"abc\": {:#010x}... {}; 56-byte vector: {:#010x}... {}",
                 word0(a),
                 a == abcSum ? std::string_view{"correct"} : std::string_view{"WRONG"},
                 word0(b),
                 b == abcdSum ? std::string_view{"correct"} : std::string_view{"WRONG"});
    }

    oneUserAtATime();

    dmaBehind(4);
    dmaBehind(64);
    dmaGivenUp();

    HW::Every<Clock> tick{period};

    while(true) {
        if(tick.due()) {
            apply(set(HW::Pin::led{}));
            auto const image = imageStart();

            auto const              ts = Clock::now();
            Kvasir::Picobin::Sha256 software{};
            auto const              softwareSum = hashWith(software, image);
            auto const              softwareTime
              = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - ts);

            auto const  t0 = Clock::now();
            Sha::Engine cpu{};
            auto const  cpuSum = hashWith(cpu, image);
            auto const  cpuTime
              = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);

            std::atomic<bool> dmaDone{false};
            auto const        t1 = Clock::now();
            Sha::Engine       dmaSha{};
            dmaSha.start();
            dmaSha.updateDma<Dma, Dma::Channel::ch0>(image, [&dmaDone] {
                dmaDone.store(true, std::memory_order_release);
            });
            bool const inTime = ended(dmaSha, dmaDone);
            auto const dmaSum = dmaSha.finish();   // in any case: the block is given back
            if(inTime) {
                auto const dmaTime
                  = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t1);

                UC_LOG_I("{} KB: software {}, CPU {}, DMA {}, digest {:#010x}... {}",
                         imageBytes / 1024,
                         softwareTime,
                         cpuTime,
                         dmaTime,
                         word0(softwareSum),
                         cpuSum.has_value() && cpuSum == softwareSum && dmaSum == softwareSum
                           ? std::string_view{"the same all three ways"}
                           : std::string_view{"DIFFER"});
            }
            apply(clear(HW::Pin::led{}));
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
