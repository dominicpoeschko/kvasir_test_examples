// 95_crc_engine: the SDK's one CRC template, Kvasir::Crc::Engine (kvasir/Util/Crc.hpp), on the board: every
// preset's check value, what each table size costs and gains over 4 KiB, the DMA sniffer against the software
// for every preset the sniffer can compute, and the incremental and resumed forms. Judges itself: one line per
// check, then CRC|DONE|ok=..|fail=..
//
// What it shows
//   - a CRC as its Rocksoft parameters with the catalogue's check value: Presets::crc32IsoHdlc and twelve
//     more, or a Params of your own; a wrong parameter set does not compile (the check value is asserted at
//     the first finish())
//   - the table size as a template argument: Engine<P, 0> bitwise, 4, 16 (the default for 16/32-bit CRCs:
//     64 bytes for CRC-32) or 256 entries (1 KiB for CRC-32); the same CRC at every size, cycles per byte
//     measured here
//   - Kvasir::DmaCrc::SnifferCalc<P, Dma, channel> (chip/rp_common/DmaCrc.hpp): the DMA sniffer behind the same
//     `type` + `calc(span)` shape as Kvasir::Crc::Calc<Engine>, mapped from the parameters at compile time;
//     a CRC the sniffer cannot do (CRC-8, CRC-32C, an odd seed) does not compile
//   - the image's CRC engine: Kvasir::DmaCrc::Sniffer<Dma, ch0> named in the hook Kvasir::Crc::ImageEngines,
//     so Kvasir::Crc::ImageEngine<P> - what CellStore, SdCard and a packager take - runs on the sniffer for the
//     seven CRCs it computes and on the software for the rest, the same CRC at every size and alignment, one
//     piece or many (word transfers for the aligned middle, byte transfers for the ends); listed in the Startup
//     list it claims its DMA channel (a second driver on it, or an unlisted Dma, does not compile) and the
//     sniffer (an RpStream image check beside it does not compile: EXAMPLE95_SNIFFER_CONFLICT)
//   - update() / finish() over pieces and resume(previous) (zlib's crc32(previous, data)) giving the
//     one-shot result
//   - zlib's crc32(previous, piece) on the sniffer: SnifferChannel::Crc32Chain (fs::log's StoreDefaults::Crc), the
//     one-shot CRC in pieces, with another sniffer user between two pieces, and from a stored previous; only on the
//     set the hook names (and so the list claims): a chain on another channel does not compile
//     (EXAMPLE95_CHAIN_UNCLAIMED)
//   - the sniffed transfers write a static word of the channel (CRC|SINK: its low byte is the last byte sniffed), so
//     a channel that does not come to rest after an abort writes nowhere else
//   - a sniffed transfer that fails is said, never a CRC: a bus error (the DMA reading SIO) makes
//     ImageEngine::failed() true and sniff() return Failure::busError; a channel paused mid-transfer (channel 1,
//     paced by DMA timer 0, clears channel 0's EN) makes the bounded wait give up: sniff() returns
//     Failure::timeout, SnifferEngine::compute the software's CRC; Kvasir::DmaCrc::failures() counts them, and the
//     next CRC on the channel is right
//   - the break-even between the software and the sniffer: CRC-32 and CRC-16/IBM-3740 over 1 .. 4096 bytes
//     from RAM and from flash, in core cycles (DWT_CYCCNT on the M33, the SysTick clock on the M0+, which has
//     no cycle counter), the median of 3 with the measurement's own cost taken off; the software at table
//     sizes 0, 16 (the default) and 256, the sniffer as sniff<>() (byte transfers) and with word
//     transfers, setup and wait included. CRCBE|<crc>|<source>|<n> B|... per size, CRCBE|BREAK|... per
//     CRC and source: the first size from which the sniffer is faster
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chip/rp_common/DmaCrc.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Runtime/LoopProfiler.hpp>
#include <kvasir/Util/Crc.hpp>
#include <limits>
#include <span>
#include <string_view>
#include <type_traits>
#ifdef EXAMPLE95_SNIFFER_CONFLICT
    #include <chip/rp_common/ImageCheck.hpp>
#endif
#include <kvasir/StartUp/StartUp.hpp>

using Clock = HW::SystickClock;

// ch0 for the sniffer, ch1 to pause ch0 mid-transfer (failures() below; the conflict build's image check otherwise);
// sniff() polls, so no callback storage.
struct DmaConfig {
    static constexpr auto numberOfChannels     = 2;
    static constexpr auto callbackFunctionSize = 0;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

// The image's CRC engine: the sniffer on channel 0 for every CRC it computes (Kvasir::Crc::ImageEngine<P>, the
// hook below). In the Startup list it claims the channel, so a driver on the same channel, or a Dma that is in no
// list, does not compile; one entry reserves the channel for every CRC that runs on it, SnifferCalc's too. It
// also provides the sniffer for calls that are done when they return, which an image check that keeps its sum in
// the sniffer across turns collides with.
using SnifferChannel = Kvasir::DmaCrc::Sniffer<Dma, Dma::Channel::ch0>;

template<>
struct Kvasir::Crc::ImageEngines<Kvasir::Tag::User> {
    using type = SnifferChannel;
};

#ifdef EXAMPLE95_SNIFFER_CONFLICT
// Must not compile: "a hardware resource is provided by two peripherals ... DMA CRC sniffer" - the pass of an
// RpStream image check (on its own channel) would be corrupted by every CRC on channel 0 between two of its turns.
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         SnifferChannel,
                                         Kvasir::ImageCheck::RpStream<Dma, Dma::Channel::ch1>>;
#else
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         SnifferChannel>;
#endif

namespace {
namespace Crc = Kvasir::Crc;
namespace P   = Kvasir::Crc::Presets;

constexpr std::string_view checkInput = "123456789";
constexpr std::size_t      bufferSize = 4096;
// Passes over the buffer per timing: enough that the clock's resolution does not matter.
constexpr std::uint32_t passes = 4;

// Not a local: 4 KB is the whole default stack. Word-aligned for the sniffer's word transfers.
alignas(4) std::array<std::byte,
                      bufferSize> buffer{};

// A fixed pseudo-random fill (xorshift32), the same on every board.
constexpr std::array<std::byte,
                     bufferSize>
pseudoRandom() {
    std::array<std::byte, bufferSize> a{};
    std::uint32_t                     x = 0x9E37'79B9U;
    for(auto& b : a) {
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        b = static_cast<std::byte>(x);
    }
    return a;
}

// The same bytes in flash (.rodata, read through the XIP cache): the break-even's second source.
alignas(4) constexpr std::array<std::byte,
                                bufferSize> flashData = pseudoRandom();

// where the timed CRCs go, so the optimiser keeps every pass
std::uint64_t volatile sink = 0;

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool good) { (good ? ok : fail) += 1; }

std::string_view verdict(bool good) {
    return good ? std::string_view{"ok"} : std::string_view{"MISMATCH"};
}

template<auto Params>
void check(std::string_view name) {
    auto const got  = Crc::Engine<Params>::compute(checkInput);
    bool const good = got == Params.check;
    judge(good);
    UC_LOG_I("CRC|CHECK|{}|{:#x}|{}", name, static_cast<std::uint64_t>(got), verdict(good));
}

// Run time, cycles per byte and table bytes of one table size; the CRC of the buffer goes to `crc`.
template<auto        Params,
         std::size_t Size>
void speed(std::string_view name,
           std::uint64_t&   crc) {
    using E       = Crc::Engine<Params, Size>;
    auto const t0 = Clock::now();
    for(std::uint32_t i = 0; i < passes; ++i) {
        // the compiler may not merge the passes or drop a result nobody reads
        asm volatile("" ::: "memory");
        sink = static_cast<std::uint64_t>(E::compute(buffer));
    }
    auto const us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
    // cycles per byte = time x clock / bytes, in tenths
    auto const tenths = static_cast<std::uint64_t>(us.count()) * (HW::clockSpeedValue / 100'000U)
                      / (std::uint64_t{bufferSize} * passes);
    auto const value  = static_cast<std::uint64_t>(E::compute(buffer));
    if(Size == 0) { crc = value; }
    bool const same = value == crc;
    judge(same);
    UC_LOG_I("CRC|SPEED|{}|table={}|bytes={}|{} for {} B|cyc/B={}.{}|crc={:#x}|{}",
             name,
             Size,
             Size * sizeof(typename E::value_type),
             us,
             bufferSize * passes,
             tenths / 10,
             tenths % 10,
             value,
             verdict(same));
}

template<auto Params,
         std::size_t... Sizes>
void speeds(std::string_view name) {
    std::uint64_t crc{};
    (speed<Params, Sizes>(name, crc), ...);
}

// The sniffer against the software, on the check input and on the buffer.
template<auto Params>
void hardware(std::string_view name) {
    using Hw = Kvasir::DmaCrc::SnifferCalc<Params, Dma, Dma::Channel::ch0>;
    using Sw = Crc::Calc<Crc::Engine<Params>>;
    for(auto const data :
        {std::as_bytes(std::span{checkInput}), std::span<std::byte const>{buffer}})
    {
        auto const hw   = Hw::calc(data);
        auto const sw   = Sw::calc(data);
        bool const good = hw == sw;
        judge(good);
        UC_LOG_I("CRC|HW|{}|{} B|sw={:#x}|hw={:#x}|{}",
                 name,
                 data.size(),
                 static_cast<std::uint32_t>(sw),
                 static_cast<std::uint32_t>(hw),
                 verdict(good));
    }
}

// Pieces and resume: the same CRC as one pass.
template<typename E>
void pieces(std::string_view name) {
    auto const whole = E::compute(buffer);
    E          e;
    e.update(std::span{buffer}.first(1)).update(std::span{buffer}.subspan(1, 1000));
    e.update(std::span{buffer}.subspan(1001));
    auto const resumed = E::resume(E::compute(std::span{buffer}.first(2048)))
                           .update(std::span{buffer}.subspan(2048))
                           .finish();
    bool const good    = e.finish() == whole && resumed == whole;
    judge(good);
    UC_LOG_I("CRC|PIECES|{}|whole={:#x}|pieces={:#x}|resumed={:#x}|{}",
             name,
             static_cast<std::uint64_t>(whole),
             static_cast<std::uint64_t>(e.finish()),
             static_cast<std::uint64_t>(resumed),
             verdict(good));
}

// ---- the image's engine: Kvasir::Crc::ImageEngine<P> against the software -----------------------------------

// The check input as bytes, for a constant expression (std::as_bytes is not constexpr).
constexpr auto checkBytes = [] {
    std::array<std::byte, 9> a{};
    for(std::size_t i = 0; i < a.size(); ++i) { a[i] = static_cast<std::byte>(checkInput[i]); }
    return a;
}();

// Sizes around the word-transfer threshold (DmaCrc.hpp: a head or a tail pays for itself from 128 bytes of words).
constexpr std::array<std::size_t, 12>
  longSizes{125, 127, 128, 129, 131, 255, 256, 257, 260, 600, 1021, 4092};

// The same CRC as Engine<P> from every engine the image chose: one span at offsets 0..3 and sizes 0..70 plus the
// long sizes, and the same bytes in pieces - a 12-byte header first (a CellStore cell's), then pseudo-random lengths.
template<auto Params>
void image(std::string_view name) {
    using Img = Crc::ImageEngine<Params>;
    using Sw  = Crc::Engine<Params>;
    constexpr bool onSniffer
      = std::is_same_v<typename Img::Selected,
                       Kvasir::DmaCrc::SnifferEngine<Params, Dma, Dma::Channel::ch0>>;
    static_assert(onSniffer == Kvasir::DmaCrc::sniffable<Params>(),
                  "the image's set takes the sniffer exactly where it computes the CRC");
    // a constant expression is the software's, whatever the image chose
    static_assert(Img::compute(checkBytes) == Params.check);

    std::uint32_t cases    = 0;
    std::uint32_t mismatch = 0;
    auto          one      = [&](std::span<std::byte const> data) {
        ++cases;
        if(Img::compute(data) != Sw::compute(data)) { ++mismatch; }
    };
    for(std::size_t offset = 0; offset < 4; ++offset) {
        for(std::size_t n = 0; n <= 70; ++n) { one(std::span{buffer}.subspan(offset, n)); }
        for(auto const n : longSizes) { one(std::span{buffer}.subspan(offset, n)); }
    }
    std::uint32_t x = 0x1234'5678U;
    for(std::size_t offset = 0; offset < 4; ++offset) {
        auto const all = std::span<std::byte const>{buffer}.subspan(offset, bufferSize - 4);
        Img        e;
        e.update(all.first(12));
        for(std::size_t at = 12; at < all.size();) {
            x ^= x << 13U;
            x ^= x >> 17U;
            x ^= x << 5U;
            std::size_t const n = std::min<std::size_t>(1 + x % 300U, all.size() - at);
            e.update(all.subspan(at, n));
            at += n;
        }
        ++cases;
        if(e.finish() != Sw::compute(all)) { ++mismatch; }
    }
    bool const good = mismatch == 0;
    judge(good);
    UC_LOG_I("CRC|IMAGE|{}|{}|cases={}|mismatch={}|{}",
             name,
             onSniffer ? std::string_view{"sniffer"} : std::string_view{"software"},
             cases,
             mismatch,
             verdict(good));
}

// ---- the break-even: software against the sniffer, in core cycles ------------------------------------------

#if KVASIR_CORE_HAS_CYCLE_COUNTER
using Cycles = Kvasir::Profile::DwtCyclesAt<HW::clockSpeedValue>;

// A J-Link session may clear DEMCR.TRCENA under the running firmware, which stops CYCCNT
// (cortex_common/Debug.hpp): a measurement across that moment is taken again.
bool cyclesRan() { return Kvasir::Core::Debug::keepCycleCounterRunning(); }

void startCycles() { Cycles::runtimeInit(); }
#else
// The Armv6-M DWT has no CYCCNT (DDI0419E Table C1-18): the SysTick clock on the processor clock,
// extended by its overrun count.
using Cycles = Kvasir::Profile::SystickCycles<Clock>;

bool cyclesRan() { return true; }

void startCycles() {}   // the SysTick clock is in the Startup list
#endif

constexpr std::array<std::size_t, 12> breakSizes{1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 4096};
static_assert(breakSizes.back() <= bufferSize);
constexpr std::size_t repeats = 3;

struct Timing {
    std::uint32_t median;
    std::uint32_t spread;   // slowest - fastest of the repeats
};

// The pointer and the size as the optimiser cannot know them: no CRC over the constexpr flash bytes is
// folded at compile time, and no call is specialised for one size.
std::span<std::byte const> opaque(std::span<std::byte const> s) {
    auto const* p = s.data();
    std::size_t n = s.size();
    asm volatile("" : "+r"(p), "+r"(n));
    return {p, n};
}

// Core cycles of `f`, the median of `Repeats` back-to-back runs, minus `overhead` (two reads of the counter).
template<typename F>
Timing cyclesOf(F const&      f,
                std::uint32_t overhead) {
    std::array<std::uint32_t, repeats> t{};
    for(auto& v : t) {
        while(true) {
            bool const          before = cyclesRan();
            std::uint32_t const t0     = Cycles::now();
            asm volatile("" ::: "memory");
            f();
            asm volatile("" ::: "memory");
            std::uint32_t const t1 = Cycles::now();
            if(before && cyclesRan()) {
                v = t1 - t0;
                break;
            }
        }
    }
    // no std::sort: libc++ keeps its unsigned-int sort out of line, in the part of the library not built here
    static_assert(repeats == 3);
    std::uint32_t const median
      = std::max(std::min(t[0], t[1]), std::min(std::max(t[0], t[1]), t[2]));
    std::uint32_t const spread = std::max({t[0], t[1], t[2]}) - std::min({t[0], t[1], t[2]});
    return {median > overhead ? median - overhead : 0U, spread};
}

template<auto        Params,
         std::size_t Table>
[[gnu::noinline]] std::uint32_t software(std::span<std::byte const> data) {
    return static_cast<std::uint32_t>(Crc::Engine<Params, Table>::compute(data));
}

// The sniffer in byte transfers: arm, start, wait for BUSY to clear, read (sniff<>(); SnifferCalc::calc moves the
// aligned middle of a long buffer in words).
template<auto Params>
[[gnu::noinline]] std::uint32_t sniffBytes(std::span<std::byte const> data) {
    // a failed transfer (none here) would be 0: the column's CRC check says MISMATCH
    return Kvasir::DmaCrc::sniff<Kvasir::DmaCrc::sniffFor<Params>(), Dma, Dma::Channel::ch0>(data)
      .value_or(0U);
}

// The same with word transfers (a quarter of the transfers), for a word-aligned buffer of whole words.
// Every CRC mode takes a word's bytes in memory order, reflected or not, CRC-16 as CRC-32: no
// SNIFF_CTRL.BSWAP (with it CRC-16/IBM-3740 and CRC-32/BZIP2 were wrong too, measured on both chips).
template<auto Params>
[[gnu::noinline]] std::uint32_t sniffWords(std::span<std::byte const> data) {
    constexpr auto s = Kvasir::DmaCrc::sniffFor<Params>();
    Kvasir::DmaCrc::armSniffer<s, Dma, Dma::Channel::ch0>();
    std::uint32_t word{};
    Dma::start<Dma::Channel::ch0,
               Kvasir::DMA::ChannelConfig{.priority       = Dma::Priority::low,
                                          .trigger        = Dma::TriggerSource::permanent,
                                          .size           = Dma::TransferSize::size32,
                                          .incrementRead  = true,
                                          .incrementWrite = false,
                                          .sniff = true}>(std::bit_cast<std::uint32_t>(&word),
                                                          std::bit_cast<std::uint32_t>(data.data()),
                                                          data.size() / 4U);
    // BUSY, not ready(): a bus error ends the transfer too, and such a channel is never ready
    while(Dma::channelState<Dma::Channel::ch0>().busy) {}
    if(Dma::busError<Dma::Channel::ch0>()) {
        // none here; it would be 0, as in sniffBytes(), and the next transfer runs again
        static_cast<void>(Dma::abort<Dma::Channel::ch0>());
        return 0U;
    }
    return Kvasir::DmaCrc::sniffResult<s, Dma>();
}

std::uint32_t measurementOverhead() {
    return cyclesOf([] {}, 0).median;
}

void settle(std::chrono::milliseconds time = std::chrono::milliseconds{5}) {
    // lets the printer empty the RTT buffer between lines, so no line is dropped and no read of it
    // falls into the next timing (the probe's reads share the bus with the core and the DMA)
    auto const end = Clock::now() + time;
    while(Clock::now() < end) {}
}

// The first size from which the sniffer is faster at that size and every larger one, 0 if never.
std::size_t firstFaster(std::array<std::uint32_t,
                                   breakSizes.size()> const& hw,
                        std::array<std::uint32_t,
                                   breakSizes.size()> const& sw) {
    std::size_t from = 0;
    for(std::size_t i = breakSizes.size(); i-- > 0;) {
        if(hw[i] >= sw[i]) { break; }
        from = breakSizes[i];
    }
    return from;
}

template<auto Params>
void breakEven(std::string_view           name,
               std::string_view           source,
               std::span<std::byte const> all,
               std::uint32_t              overhead) {
    using Column = std::array<std::uint32_t, breakSizes.size()>;
    Column sw0{};
    Column sw16{};
    Column sw256{};
    Column hw8{};
    Column hw32{};
    for(std::size_t i = 0; i < breakSizes.size(); ++i) {
        auto const    data = opaque(all.first(breakSizes[i]));
        std::uint32_t c0{};
        std::uint32_t c16{};
        std::uint32_t c256{};
        std::uint32_t h8{};
        std::uint32_t h32{};
        auto const    t0   = cyclesOf([&] { c0 = software<Params, 0>(data); }, overhead);
        auto const    t16  = cyclesOf([&] { c16 = software<Params, 16>(data); }, overhead);
        auto const    t256 = cyclesOf([&] { c256 = software<Params, 256>(data); }, overhead);
        auto const    tb   = cyclesOf([&] { h8 = sniffBytes<Params>(data); }, overhead);
        // word transfers only over whole words: below 4 bytes the column says 0 and never wins
        bool const words = breakSizes[i] % 4U == 0;
        auto const tw
          = words ? cyclesOf([&] { h32 = sniffWords<Params>(data); }, overhead) : Timing{};
        sw0[i]          = t0.median;
        sw16[i]         = t16.median;
        sw256[i]        = t256.median;
        hw8[i]          = tb.median;
        hw32[i]         = words ? tw.median : std::numeric_limits<std::uint32_t>::max();
        bool const same = c0 == c16 && c16 == c256 && c16 == h8 && (!words || c16 == h32);
        judge(same);
        auto const jitter = std::max({t0.spread, t16.spread, t256.spread, tb.spread, tw.spread});
        UC_LOG_I("CRCBE|{}|{}|{} B|sw0={}|sw16={}|sw256={}|hw8={}|hw32={}|jitter={}|crc={:#x}|{}",
                 name,
                 source,
                 breakSizes[i],
                 t0.median,
                 t16.median,
                 t256.median,
                 tb.median,
                 tw.median,
                 jitter,
                 c16,
                 same ? std::string_view{"ok"} : std::string_view{"MISMATCH"});
        if(!same) {
            UC_LOG_W("CRCBE|{}|{}|{} B|sw0={:#x}|sw256={:#x}|hw8={:#x}|hw32={:#x}",
                     name,
                     source,
                     breakSizes[i],
                     c0,
                     c256,
                     h8,
                     h32);
        }
        settle();
    }
    UC_LOG_I(
      "CRCBE|BREAK|{}|{}|hw8 from: sw0 {} B, sw16 {} B, sw256 {} B|hw32 from: sw0 {} B, sw16 {} B, "
      "sw256 {} B",
      name,
      source,
      firstFaster(hw8, sw0),
      firstFaster(hw8, sw16),
      firstFaster(hw8, sw256),
      firstFaster(hw32, sw0),
      firstFaster(hw32, sw16),
      firstFaster(hw32, sw256));
    settle();
}

// ---- Crc32Chain: zlib's crc32(previous, piece) on the sniffer, as fs::log's store takes it ------------------
// The same CRC as one pass: in pieces (the store's records: header, name, payload pieces), with another user of the
// sniffer between two pieces (the chain goes on in the software from its previous), and from a previous out of
// storage (the software from the start).
void chain() {
#ifdef EXAMPLE95_CHAIN_UNCLAIMED
    // Must not compile: "Kvasir::DmaCrc::Crc32Chain runs on the image's CRC engine set ..." - channel 1 is no set the
    // hook names, so nothing claims it for the chain (nor the sniffer).
    using Chain = Kvasir::DmaCrc::Sniffer<Dma, Dma::Channel::ch1>::Crc32Chain;
#else
    using Chain = SnifferChannel::Crc32Chain;
#endif
    auto const    all   = opaque(std::span<std::byte const>{buffer});
    auto const    whole = Crc::Crc32::compute(all);
    std::uint32_t c     = 0;
    std::uint32_t x     = 0x2545'F491U;
    for(std::size_t at = 0; at < all.size();) {
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        std::size_t const n = std::min<std::size_t>(1 + x % 300U, all.size() - at);
        c                   = Chain::crc32(c, all.subspan(at, n));
        at += n;
    }
    std::uint32_t d     = Chain::crc32(0, all.first(1000));
    auto const    other = Crc::ImageEngine<P::crc32IsoHdlc>::compute(opaque(std::span{checkBytes}));
    d                   = Chain::crc32(d, all.subspan(1000));
    auto const stored   = Crc::Crc32::compute(all.first(2048));
    auto const resumed  = Chain::crc32(stored, all.subspan(2048));
    bool const inPieces = c == whole;
    bool const interleaved = d == whole && other == P::crc32IsoHdlc.check;
    bool const fromStored  = resumed == whole;
    judge(inPieces);
    judge(interleaved);
    judge(fromStored);
    UC_LOG_I("CRC|CHAIN|whole={:#x}|pieces={:#x}|interleaved={:#x}|stored={:#x}|{}",
             whole,
             c,
             d,
             resumed,
             verdict(inPieces && interleaved && fromStored));
}

// ---- failures: a sniffed transfer that hits a bus error or does not finish ---------------------------------
// SIO is not on the system bus - "it can only be accessed by the processors" (RP2040 datasheet 2.3.1 md l.1447), "not
// visible from the DMA bus ports" (RP2350 12.6.7 md l.59127) - so a DMA read of it is a bus error.
constexpr std::uint32_t sioBase = 0xd000'0000U;

// What ch1 writes into ch0's AL1_CTRL (no trigger): ch0's own control word, then 0 again and again.
alignas(4) std::array<std::uint32_t,
                      32> sabotage{};

// A stuck channel on demand: ch1 makes 32 transfers paced by DMA timer 0 at one per 256 clk_sys ("roughly once every
// n clk_sys clocks", RP2040 2.5.5.1 md l.5683, RP2350 12.6.8.1 md l.59199) into ch0's AL1_CTRL - the control word the
// sniffer's transfer of `Size` runs with (nothing changes, whether ch0 runs yet or not), then 0: EN clear, "clearing
// EN while BUSY is high pauses the channel, and BUSY will stay high while paused" (CTRL_TRIG.BUSY, RP2040 Table 125
// md l.6381, RP2350 md l.60098). Started right before the CRC: a 0 lands every 256 cycles from 256 to ~8000 cycles
// later, so one lands inside the transfer of 4096 bytes (1350 cycles in words, 5200 in bytes) however long the code
// before its start takes (a 0 before the start is undone by the start's CTRL_TRIG write; with only one 0, 256-512
// cycles in, the word case missed on a later image: that code runs from flash, its time moves with the image). ch1 is
// done ~55 us later, long before the wait gives up.
template<Dma::TransferSize Size>
void pauseChannel0Soon() {
    sabotage.fill(0U);
    sabotage[0]
      = Dma::controlWord<Dma::Channel::ch0,
                         Kvasir::DMA::ChannelConfig{.priority       = Dma::Priority::low,
                                                    .trigger        = Dma::TriggerSource::permanent,
                                                    .size           = Size,
                                                    .incrementRead  = true,
                                                    .incrementWrite = false,
                                                    .sniff          = true}>();
    apply(write(Dma::Regs::TIMER0::x, Kvasir::Register::value<1U>()),
          write(Dma::Regs::TIMER0::y, Kvasir::Register::value<256U>()));
    Dma::start<Dma::Channel::ch1,
               Kvasir::DMA::ChannelConfig{.priority       = Dma::Priority::high,
                                          .trigger        = Dma::TriggerSource::timer0,
                                          .size           = Dma::TransferSize::size32,
                                          .incrementRead  = true,
                                          .incrementWrite = false}>(
      Dma::Regs::CH<0>::AL1_CTRL::Addr::value,
      std::bit_cast<std::uint32_t>(sabotage.data()),
      sabotage.size());
}

// The sniffed transfers' dummy destination is a static word of the channel (DmaCrc.hpp Detail::sniffSink), not a stack
// word: a byte sniff of "123456789" leaves its last byte, '9', in the word's low byte (8-bit writes to one address;
// SRAM takes the addressed byte lane of the replicated data, RP2040 datasheet 2.5.1.1 md l.5410, RP2350 12.6.2.1 md
// l.58601). The word is written 0 before and read after through volatile accesses: the DMA writes it, not the code.
void sniffSinkWritten() {
    namespace D         = Kvasir::DmaCrc;
    auto volatile& word = D::Detail::sniffSink<Dma, Dma::Channel::ch0>;
    word                = 0U;
    auto const crc
      = D::sniff<D::Sniff::crc32(), Dma, Dma::Channel::ch0>(opaque(std::span{checkBytes}));
    std::uint32_t const seen = word;
    bool const          good = crc == P::crc32IsoHdlc.check && (seen & 0xFFU) == 0x39U;
    judge(good);
    UC_LOG_I(
      "CRC|SINK|sniffSink after a byte sniff of \"123456789\" {:#010x} (low byte '9' = 0x39)|crc "
      "{:#x}|{}",
      seen,
      crc.value_or(0),
      verdict(good));
}

// A failed transfer is said, never a CRC: the engine's failed() after update(), sniff()'s Failure; compute() is the
// software's CRC instead; each failure counted in failures(); the next CRC on the same channel is right again.
void failures() {
    namespace D       = Kvasir::DmaCrc;
    using Hw          = D::SnifferEngine<P::crc32IsoHdlc, Dma, Dma::Channel::ch0>;
    auto const sio    = std::span<std::byte const>{std::bit_cast<std::byte const*>(sioBase), 8};
    auto const all    = opaque(std::span<std::byte const>{buffer});
    auto const before = D::failures();
    auto const sw     = Crc::Crc32::compute(all);

    bool engineFailed = false;
    {
        // an engine holds the sniffer until it is gone: the sniff() below inside this scope would be a second user
        // (the debug check of DmaCrcHold.hpp panics there)
        Crc::ImageEngine<P::crc32IsoHdlc> e;
        e.update(sio);
        engineFailed = e.failed();
    }
    auto const errors1 = D::failures().busErrors - before.busErrors;
    bool const caught  = engineFailed && errors1 == 1;
    judge(caught);
    auto const bytes = D::sniff<D::Sniff::crc32(), Dma, Dma::Channel::ch0>(sio);
    bool const said  = !bytes && bytes.error() == D::Failure::busError;
    judge(said);
    auto const after
      = D::sniff<D::Sniff::crc32(), Dma, Dma::Channel::ch0>(opaque(std::span{checkBytes}));
    bool const again = after == P::crc32IsoHdlc.check;
    judge(again);
    UC_LOG_I("CRC|FAIL|bus error|engine failed={}|sniff={}|bus errors {}|then {:#x}|{}",
             engineFailed,
             bytes ? std::string_view{"a value"} : std::string_view{"busError"},
             D::failures().busErrors - before.busErrors,
             after.value_or(0),
             verdict(caught && said && again));

    pauseChannel0Soon<Dma::TransferSize::size8>();
    auto const stuck    = D::sniff<D::Sniff::crc32(), Dma, Dma::Channel::ch0>(all);
    bool const timedOut = !stuck && stuck.error() == D::Failure::timeout;
    judge(timedOut);
    auto const failedBefore = D::failures();
    pauseChannel0Soon<Dma::TransferSize::size32>();
    auto const fallback = Hw::compute(all);
    auto const counted  = (D::failures().timeouts + D::failures().busErrors)
                        - (failedBefore.timeouts + failedBefore.busErrors);
    bool const kept     = fallback == sw && counted == 1;
    judge(kept);
    auto const next = Crc::ImageEngine<P::crc32IsoHdlc>::compute(all);
    bool const fine = next == sw;
    judge(fine);
    UC_LOG_I(
      "CRC|FAIL|stuck channel|sniff={}|compute={:#x} (software {:#x})|then {:#x}|timeouts {}|{}",
      stuck ? std::string_view{"a value"} : std::string_view{"timeout"},
      fallback,
      sw,
      next,
      D::failures().timeouts - before.timeouts,
      verdict(timedOut && kept && fine));
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("95_crc_engine: Kvasir::Crc::Engine, {} B buffer, the sniffer on DMA channel 0",
             bufferSize);

    buffer = flashData;

    check<P::crc8Smbus>("CRC-8/SMBUS");
    check<P::crc8MaximDow>("CRC-8/MAXIM-DOW");
    check<P::crc8Nrsc5>("CRC-8/NRSC-5");
    check<P::crc8Htu21d>("CRC-8/HTU21D");
    check<P::crc7Mmc>("CRC-7/MMC");
    check<P::crc16Xmodem>("CRC-16/XMODEM");
    check<P::crc16Ibm3740>("CRC-16/IBM-3740");
    check<P::crc16Kermit>("CRC-16/KERMIT");
    check<P::crc16X25>("CRC-16/X-25");
    check<P::crc32IsoHdlc>("CRC-32/ISO-HDLC");
    check<P::crc32Bzip2>("CRC-32/BZIP2");
    check<P::crc32Mpeg2>("CRC-32/MPEG-2");
    check<P::crc32c>("CRC-32C");

    speeds<P::crc32IsoHdlc, 0, 4, 16, 256>("CRC-32/ISO-HDLC");
    speeds<P::crc16Xmodem, 0, 4, 16, 256>("CRC-16/XMODEM");
    speeds<P::crc8Nrsc5, 0, 4, 16, 256>("CRC-8/NRSC-5");

    hardware<P::crc32IsoHdlc>("CRC-32/ISO-HDLC");
    hardware<P::crc32Bzip2>("CRC-32/BZIP2");
    hardware<P::crc32Mpeg2>("CRC-32/MPEG-2");
    hardware<P::crc16Xmodem>("CRC-16/XMODEM");
    hardware<P::crc16Ibm3740>("CRC-16/IBM-3740");
    hardware<P::crc16Kermit>("CRC-16/KERMIT");
    hardware<P::crc16X25>("CRC-16/X-25");

    pieces<Crc::Crc32>("CRC-32/ISO-HDLC");
    pieces<Crc::Crc16Ccitt<>>("CRC-16/IBM-3740");
    pieces<Crc::Crc8MaximDow<>>("CRC-8/MAXIM-DOW");

    image<P::crc8Smbus>("CRC-8/SMBUS");
    image<P::crc8MaximDow>("CRC-8/MAXIM-DOW");
    image<P::crc8Nrsc5>("CRC-8/NRSC-5");
    image<P::crc8Htu21d>("CRC-8/HTU21D");
    image<P::crc7Mmc>("CRC-7/MMC");
    image<P::crc16Xmodem>("CRC-16/XMODEM");
    image<P::crc16Ibm3740>("CRC-16/IBM-3740");
    image<P::crc16Kermit>("CRC-16/KERMIT");
    image<P::crc16X25>("CRC-16/X-25");
    image<P::crc32IsoHdlc>("CRC-32/ISO-HDLC");
    image<P::crc32Bzip2>("CRC-32/BZIP2");
    image<P::crc32Mpeg2>("CRC-32/MPEG-2");
    image<P::crc32c>("CRC-32C");

    chain();
    sniffSinkWritten();
    failures();

    // the lines above first: the printer still reading them made the first CRC-32 timings 5 % noisier
    settle(std::chrono::milliseconds{200});
    startCycles();
    std::uint32_t const overhead = measurementOverhead();
    UC_LOG_I(
      "CRCBE|{}|median of {}|measurement overhead {} cycles taken off|ram at {:#x}, flash at {:#x}",
      Cycles::name,
      repeats,
      overhead,
      std::bit_cast<std::uint32_t>(buffer.data()),
      std::bit_cast<std::uint32_t>(flashData.data()));
    settle();
    breakEven<P::crc32IsoHdlc>("CRC-32/ISO-HDLC", "ram", buffer, overhead);
    breakEven<P::crc32IsoHdlc>("CRC-32/ISO-HDLC", "flash", flashData, overhead);
    breakEven<P::crc16Ibm3740>("CRC-16/IBM-3740", "ram", buffer, overhead);
    breakEven<P::crc16Ibm3740>("CRC-16/IBM-3740", "flash", flashData, overhead);

    UC_LOG_I("CRC|DONE|ok={}|fail={}", ok, fail);

    // A loop with work in it: `while(true) { StackProtector::turn(); }` alone has no side effect while
    // the stack is intact, so the compiler may take it to end - and the handler's assert is its only
    // way out.
    HW::Every<Clock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
