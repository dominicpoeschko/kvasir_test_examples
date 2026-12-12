// 34_dma_crc32: checksums by the DMA controller's sniffer. A 4 KB buffer is run through the
// sniffer once a second as CRC-32, CRC-16/CCITT and a 32-bit sum, each checked against a
// software reference; then the CRC-32 is appended to a message and the sniffer verifies
// the whole thing to the residue, the way a receiver would. pico-examples' dma/sniff_crc.
//
// What it shows
//   - Kvasir::DmaCrc::sniff<Sniff, Dma, channel>(bytes) (chip/rp_common/DmaCrc.hpp): a channel
//     reads the buffer into a one-byte dummy destination while the sniffer accumulates;
//     nothing is copied, and it runs at bus speed (about a microsecond per 100 bytes)
//   - the named presets: Sniff::crc32() is the IEEE 802.3 / zlib CRC-32 (reflected, seed
//     and final xor all ones: the hardware's CRC32R with OUT_REV and OUT_INV), crc32Bzip2(),
//     crc16Ccitt(), crc16X25(), sum32(), parity(); a Sniff of your own is five fields
//   - the bitwise references are the SDK's software engines without a table (Kvasir::Crc::Crc32T<0>,
//     Crc16Ccitt<0>), which are constexpr: the catalogue's check values over "123456789" and the residue are
//     static_asserts, so the reference is known right before the hardware is compared to it
//   - sniff() with this core's interrupts masked (an InterruptGuard): it polls the channel,
//     so it needs no interrupt and returns the same value as with them on
//   - the residue check: CRC-32 over data + its own CRC-32 (little endian) is a constant,
//     which with the inverted output reads as 0x2144DF1C; without the inversion, zero. The
//     CRC goes into the message by std::bit_cast, on a build that asserts the byte order
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chip/rp_common/DmaCrc.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// One channel for the sniffer's transfers. sniff() waits on the channel's BUSY bit, so no
// callback storage.
struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 0;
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
using Kvasir::DmaCrc::Sniff;
// the bitwise software engines (kvasir/Util/Crc.hpp): what the sniffer's result is compared with
using Crc32Reference = Kvasir::Crc::Crc32T<0>;
using Crc16Reference = Kvasir::Crc::Crc16Ccitt<0>;

constexpr std::size_t bufferSize = 4096;
constexpr auto        period     = 1s;

// Every fifth round the message is corrupted on purpose, so the residue check fails.
constexpr std::uint32_t corruptEvery = 5;

// Not a local: 4 KB is the whole default stack (MIN_STACK_SIZE).
std::array<std::byte, bufferSize> buffer{};

// The classic check value input from the CRC catalogue, as bytes the constexpr references
// can take, and the catalogue's values for it.
constexpr std::string_view checkInput = "123456789";

constexpr auto checkBytes = [] {
    std::array<std::byte, checkInput.size()> b{};
    std::ranges::transform(checkInput, b.begin(), [](char c) { return static_cast<std::byte>(c); });
    return b;
}();

constexpr std::uint32_t crc32Check      = 0xCBF4'3926U;
constexpr std::uint16_t crc16CcittCheck = 0x29B1U;

static_assert(Crc32Reference::compute(checkBytes) == crc32Check);
static_assert(Crc16Reference::compute(checkBytes) == crc16CcittCheck);

// The CRC is appended as its four bytes in memory order: little endian on this core, which
// is what makes the residue below the standard's constant. Said once, checked once.
static_assert(std::endian::native == std::endian::little);

using CrcBytes = std::array<std::byte, sizeof(std::uint32_t)>;

/// `payload` followed by its CRC-32, the frame a receiver would see.
template<std::size_t N>
constexpr std::array<std::byte,
                     N + sizeof(std::uint32_t)>
withCrc32(std::array<std::byte,
                     N> const& payload,
          std::uint32_t        crc) {
    std::array<std::byte, N + sizeof(std::uint32_t)> frame{};
    std::ranges::copy(payload, frame.begin());
    std::ranges::copy(std::bit_cast<CrcBytes>(crc), frame.begin() + N);
    return frame;
}

// CRC-32 of any message followed by its own CRC-32 (little endian), with the output
// inversion of the standard algorithm: the residue. Checked over the catalogue's input.
constexpr std::uint32_t crc32Residue = 0x2144'DF1CU;

static_assert(Crc32Reference::compute(withCrc32(checkBytes,
                                                Crc32Reference::compute(checkBytes)))
              == crc32Residue);

// The message the loop frames and verifies: the check input with room for its CRC-32.
auto message = withCrc32(checkBytes, 0);

// How long `f` takes, as a duration: the unit stays attached to the number all the way
// into the log line.
template<typename F>
std::chrono::microseconds timed(F&& f) {
    auto const t0 = Clock::now();
    f();
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("34_dma_crc32: sniffer on DMA channel 0, {} byte buffer, every {}",
             bufferSize,
             period);

    // The catalogue's check values, so the hardware is known good before the loop. The
    // software references met them at compile time (the static_asserts above).
    {
        // a Kvasir::Result: the CRC, or the Failure of a transfer that timed out or hit a bus error (0 in the lines)
        auto const hw32
          = Kvasir::DmaCrc::sniff<Sniff::crc32(), Dma, Dma::Channel::ch0>(checkBytes).value_or(0U);
        auto const hw16
          = Kvasir::DmaCrc::sniff<Sniff::crc16Ccitt(), Dma, Dma::Channel::ch0>(checkBytes)
              .value_or(0U);
        UC_LOG_I("\"{}\": CRC-32 {:#010x} (expect {:#010x}), CRC-16/CCITT {:#06x} (expect {:#06x})",
                 checkInput,
                 hw32,
                 crc32Check,
                 hw16,
                 crc16CcittCheck);
    }

    // The same with this core's interrupts masked: sniff() polls, it does not wait for one.
    {
        std::uint32_t masked{};
        {
            Kvasir::Core::IrqGuard const guard{};
            masked = Kvasir::DmaCrc::sniff<Sniff::crc32(), Dma, Dma::Channel::ch0>(checkBytes)
                       .value_or(0U);
        }
        UC_LOG_I("interrupts masked: CRC-32 {:#010x}, {}",
                 masked,
                 masked == crc32Check ? std::string_view{"match"} : std::string_view{"MISMATCH"});
    }

    HW::Every<Clock> tick{period};
    std::uint32_t    round = 0;

    while(true) {
        if(tick.due()) {
            ++round;
            apply(set(HW::Pin::led{}));

            for(std::size_t i = 0; i < bufferSize; ++i) {
                buffer[i] = static_cast<std::byte>((i * 7U + round * 13U) & 0xFFU);
            }
            auto const bytes = std::span<std::byte const>{buffer};

            std::uint32_t hw32{};
            auto const    hwTime = timed([&] {
                hw32
                  = Kvasir::DmaCrc::sniff<Sniff::crc32(), Dma, Dma::Channel::ch0>(bytes).value_or(
                    0U);
            });
            std::uint32_t sw32{};
            auto const    swTime = timed([&] { sw32 = Crc32Reference::compute(bytes); });

            auto const hw16
              = Kvasir::DmaCrc::sniff<Sniff::crc16Ccitt(), Dma, Dma::Channel::ch0>(bytes).value_or(
                0U);
            auto const sw16 = Crc16Reference::compute(bytes);

            auto const hwSum
              = Kvasir::DmaCrc::sniff<Sniff::sum32(), Dma, Dma::Channel::ch0>(bytes).value_or(0U);
            auto const swSum
              = std::ranges::fold_left(bytes, std::uint32_t{0}, [](std::uint32_t sum, std::byte b) {
                    return sum + std::to_integer<std::uint32_t>(b);
                });

            UC_LOG_I(
              "round {}: CRC-32 {:#010x} in {} (software {}, {}), CRC-16 {:#06x} ({}), "
              "sum {:#010x} ({})",
              round,
              hw32,
              hwTime,
              swTime,
              hw32 == sw32 ? std::string_view{"match"} : std::string_view{"MISMATCH"},
              hw16,
              hw16 == sw16 ? std::string_view{"match"} : std::string_view{"MISMATCH"},
              hwSum,
              hwSum == swSum ? std::string_view{"match"} : std::string_view{"MISMATCH"});

            // Append, then verify as a receiver would: the CRC over everything is the residue.
            auto const payload = std::span<std::byte const>{message}.first(checkBytes.size());
            auto const crc
              = Kvasir::DmaCrc::sniff<Sniff::crc32(), Dma, Dma::Channel::ch0>(payload).value_or(0U);
            std::ranges::copy(std::bit_cast<CrcBytes>(crc), message.begin() + checkBytes.size());
            if(round % corruptEvery == 0) { message[0] ^= std::byte{1}; }
            auto const residue = Kvasir::DmaCrc::sniff<Sniff::crc32(), Dma, Dma::Channel::ch0>(
                                   std::span<std::byte const>{message})
                                   .value_or(0U);
            UC_LOG_I("message + CRC: residue {:#010x}, {}",
                     residue,
                     residue == crc32Residue ? std::string_view{"intact"}
                                             : std::string_view{"CORRUPT"});
            message[0] = checkBytes[0];

            apply(clear(HW::Pin::led{}));
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
