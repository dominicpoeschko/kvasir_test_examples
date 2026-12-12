// 65_sha256: the RP2350's SHA-256 block. At boot two FIPS test vectors are hashed and
// checked against their known digests; then, once a second, 64 KB of the firmware image
// (from flash, through the XIP cache) is hashed twice: by the CPU feeding the block, and
// by a DMA channel paced by the block's request line. pico-examples' sha/sha256.
//
// What it shows
//   - Kvasir::Sha256::Sha256<> (chip/rp_common/Sha256.hpp): start() / update() / finish()
//     over the accelerator, which does the compression but not the padding; hash() for
//     one call
//   - updateDma<Dma, channel>(bytes, callback): the DMA channel with the SHA256 TREQ
//     writes 32-bit words into WDATA as fast as the block takes them; the driver hashes
//     the last partial block by CPU and finish() pads; the loop waits for the completion
//     with a deadline, not for ever
//   - the numbers: the block takes about 20 cycles per word either way, so the DMA form
//     is about the CPU being free, not about speed; and a firmware self-check is 64 KB in
//     a few milliseconds
//   - the known digests parsed from hex by a consteval function into an optional, with a
//     static_assert that names the vector when the parse fails: a typo in a vector is a
//     build error; the first word of a digest through std::byteswap(std::bit_cast(...))
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <atomic>
#include <bit>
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
        d[i] = static_cast<std::uint8_t>((hi << 4) | lo);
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

std::atomic<bool> dmaDone{false};
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("65_sha256: the SHA-256 block, FIPS vectors then {} KB of the image by CPU and by DMA",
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

    HW::Every<Clock> tick{period};

    while(true) {
        if(tick.due()) {
            apply(set(HW::Pin::led{}));
            auto const image = imageStart();

            auto const t0     = Clock::now();
            auto const cpuSum = Sha::hash(image);
            auto const cpuTime
              = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);

            dmaDone.store(false, std::memory_order_relaxed);
            auto const t1 = Clock::now();
            Sha::start();
            Sha::updateDma<Dma, Dma::Channel::ch0>(image, [] {
                dmaDone.store(true, std::memory_order_release);
            });
            auto const deadline = t1 + dmaTimeout;
            while(!dmaDone.load(std::memory_order_acquire) && Clock::now() < deadline) {}
            if(!dmaDone.load(std::memory_order_acquire)) {
                UC_LOG_W(
                  "DMA hash not complete after {}: the channel is stuck; no digest this round",
                  dmaTimeout);
            } else {
                auto const dmaSum = Sha::finish();
                auto const dmaTime
                  = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t1);

                UC_LOG_I("{} KB: CPU {}, DMA {}, digest {:#010x}... {}{}",
                         imageBytes / 1024,
                         cpuTime,
                         dmaTime,
                         word0(cpuSum),
                         cpuSum == dmaSum ? std::string_view{"same both ways"}
                                          : std::string_view{"DIFFER"},
                         Sha::overrun() ? std::string_view{", overrun flagged"}
                                        : std::string_view{""});
            }
            apply(clear(HW::Pin::led{}));
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
