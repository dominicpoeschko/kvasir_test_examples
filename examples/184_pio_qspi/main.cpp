// 184_pio_qspi: the QSPI panel transport (chip_rp_common pio/PioQspi.hpp, Kvasir::Display::PioQspi) on a bare board,
// judged by the chip itself. A second PIO block samples the six pins on every rising clock edge (DMA into a buffer),
// and a machine on the transport's own block answers the register read on D0. Every second one round: a command, a
// pixel write, a colour fill, a register read, a pixel write after the read, a long fill timed against the clock
// rate, a payload stalled on purpose. One line per check, then QSPI|DONE|ok=..|fail=..
//
// What it shows
//   - PioQspi<Clock, Dma, channel, priority, Config>: one PIO state machine and one DMA channel; the framing of a
//     DCS panel - instruction byte, the 24-bit address {00h, command, 00h}, then single-lane parameters (02h) or
//     pixels on four lanes (32h), each bit MSB first, the nibble's MSB on D3 (CO5300 datasheet 5.2.1, md l.757)
//   - writeCommand() (synchronous, at most four parameters), writePixels() and fillPixels() (asynchronous: turn()
//     until idle(); RAMWR 2Ch or, continued, RAMWRC 3Ch), readRegister(instruction, command, dummyBytes, out) at
//     readBaudRate (a 64-byte read timed), the lanes released for the turnaround (pull-ups on D1..D3 make it
//     visible) and driven again afterwards
//   - the bus rate: a 4096-pixel fill takes the time its baudRate says, header included
//   - failed() / link() / clearError(): a payload whose machine stops under it fails after Config::timeout, the chip
//     select is released, link() says absent until clearError() - the transport has no lever of its own (DcsPanel's
//     retry clears it); the next frame is right again
//   - a sampler on another PIO block: `foreignPads` for six pads the transport owns (the input is always connected)
//   - a responder on the transport's block: a pad has one PIO function, so only a machine of that block can drive D0
//     once the transport lets go of it (PIO keeps the last level and direction a machine wrote: RP2040 datasheet
//     3.5.6.1, md l.19222; RP2350 11.5.6.1)
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <bit>
#include <chip/rp_common/DMA.hpp>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chip/rp_common/pio/PioQspi.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock   = HW::TimerClock;     // 1 us ticks: the transport's deadlines and the rate check
using Systick = HW::SystickClock;   // the log's clock (HW::LogClock): listed so it runs

namespace HW {
// Six consecutive GPIOs - the four lanes, the clock, the chip select - so one `in pins, 6` reads all of them. Nothing
// is wired to them: the PIO reads every pad's input whatever drives it.
inline constexpr int firstQspiPin = 10;
using QspiD0                      = Gpio<firstQspiPin>;
using QspiD1                      = Gpio<firstQspiPin + 1>;
using QspiD2                      = Gpio<firstQspiPin + 2>;
using QspiD3                      = Gpio<firstQspiPin + 3>;
using QspiSck                     = Gpio<firstQspiPin + 4>;
using QspiCs                      = Gpio<firstQspiPin + 5>;
using QspiPins                    = brigand::list<QspiD0, QspiD1, QspiD2, QspiD3, QspiSck, QspiCs>;

struct QspiConfig {
    static constexpr auto clockSpeed = clockSpeedValue;
    // a sixteenth of clk_sys (9.375 MHz on the Feather, 7.8125 MHz on the Pico): eight cycles a clock phase, so the
    // sampler's three instructions a bit keep up. A panel takes up to 50 MHz (ClockSpeed / 4 at 200 MHz); the framing
    // is the same at every rate
    static constexpr auto baudRate     = clockSpeedValue / 16;
    static constexpr auto readBaudRate = 5'000'000;
    static constexpr auto timeout      = 20ms;   // one transfer's deadline (default 250 ms)

    static constexpr auto csPinLocation   = QspiCs{};
    static constexpr auto sclkPinLocation = QspiSck{};
    static constexpr auto d0PinLocation   = QspiD0{};
    static constexpr auto d1PinLocation   = QspiD1{};
    static constexpr auto d2PinLocation   = QspiD2{};
    static constexpr auto d3PinLocation   = QspiD3{};

    static constexpr auto pioInstance = 0;
    static constexpr auto smInstance  = 0;
};
}   // namespace HW

// ch0: the transport's payload (polled through turn(): no callback); ch1: the sampler's edges into RAM
struct DmaConfig {
    static constexpr auto numberOfChannels     = 2;
    static constexpr auto callbackFunctionSize = 0;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

using Qspi
  = Kvasir::Display::PioQspi<Clock, Dma, Dma::Channel::ch0, Dma::Priority::high, HW::QspiConfig>;

// The panel's side of a register read, on D0 of the transport's own block. Armed with two words (the number of bits it
// drives - 1, then those bits MSB first); it counts the 32 header edges, takes D0 after the read's first rising edge
// (the transport released the lanes with `set pindirs, 0` before it) and puts the next bit out after every falling
// edge, as a panel does (CO5300 datasheet 5.2.3, md l.907). Pins relative to the in base, D0: SCK is 4, CS is 5. It
// never lets go of D0: the transport's `set pindirs, 0b1111` after the read makes the four lanes its outputs again.
struct ReadResponder : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    constexpr int sck = 4;
    constexpr int cs  = 5;
    a.pull();                    // bits to drive - 1
    a.out(Out::x, 32);           //
    a.pull();                    // the bits, MSB first
    a.wait(0, Wait::pin, cs);    // the frame begins
    a.set(Set::y, 31);           // instruction, 00h, command, 00h
    a.label("header");           //
    a.wait(1, Wait::pin, sck);   //
    a.wait(0, Wait::pin, sck);   //
    a.jmp(Cond::yDec, "header");
    a.wait(1, Wait::pin, sck);   // the read's first edge: the lanes are released
    a.set(Set::pindirs, 1);      // D0 is driven from here
    a.label("bit");
    a.wait(0, Wait::pin, sck);   // falling edge: the next bit
    a.out(Out::pins, 1);         //
    a.wait(1, Wait::pin, sck);   // rising edge: the transport samples it
    a.jmp(Cond::xDec, "bit");
})> {};

// One word a rising clock edge: D0..D3, SCK and CS as bits 0..5 (autopush at 6, shift left), sampled on the edge the
// panel samples. Low first, then high: a clock a stopped machine left high is no edge (after the stalled payload
// below SCK may stay high until the next frame's first instruction drives it low; the panel samples on rising edges
// only, CO5300 datasheet 5.2, md l.710). Three instructions a bit at full speed; the transport gives it sixteen.
struct EdgeSampler : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.wait(0, Wait::pin, 4);   // SCK low
    a.wait(1, Wait::pin, 4);   // SCK rises
    a.in(In::pins, 6);         // D0..D3, SCK, CS
})> {};

namespace HW {
struct ResponderSm {
    static constexpr auto clockSpeed = clockSpeedValue;
    static constexpr auto pioInstance
      = QspiConfig::pioInstance;   // D0's pad has this block's function
    static constexpr auto   smInstance    = 1;
    static constexpr auto   programOffset = Kvasir::Display::QspiPanelProgram::instructions.size();
    static constexpr double clockDiv      = 1.0;
    static constexpr auto   inPins        = QspiPins{};
    // the transport configures these pads; the responder reads them and drives D0 through its SET/OUT mapping, which
    // main() points at D0 (named here as an output, D0 would get a second pin action: two providers of one pad)
    static constexpr auto foreignPads   = QspiPins{};
    static constexpr bool outShiftRight = false;   // MSB first
    static constexpr bool startEnabled  = false;   // main() maps D0 first
};

struct SamplerSm {
    static constexpr auto     clockSpeed    = clockSpeedValue;
    static constexpr auto     pioInstance   = 1;
    static constexpr auto     smInstance    = 0;
    static constexpr double   clockDiv      = 1.0;
    static constexpr auto     inPins        = QspiPins{};
    static constexpr auto     foreignPads   = QspiPins{};
    static constexpr bool     autopush      = true;
    static constexpr unsigned pushThreshold = 6;
    static constexpr bool     inShiftRight  = false;   // the six pins in bits 5..0
    static constexpr bool     joinRx        = true;
    static constexpr bool     startEnabled  = false;   // each capture starts it
};
}   // namespace HW

using Responder = Kvasir::Pio::StateMachine<ReadResponder, HW::ResponderSm>;
using Sampler   = Kvasir::Pio::StateMachine<EdgeSampler, HW::SamplerSm>;

static_assert(HW::ResponderSm::programOffset + ReadResponder::instructions.size() <= 32,
              "the responder fits behind the transport's program on its block");

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Systick,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Qspi,
                                         Responder,
                                         Sampler>;

namespace {
constexpr auto samplerCh = Dma::Channel::ch1;

constexpr std::uint32_t d0Bit  = 1U << 0U;
constexpr std::uint32_t lanesM = 0xFU;
constexpr std::uint32_t sckBit = 1U << 4U;
constexpr std::uint32_t csBit  = 1U << 5U;

// the longest captured frame: eight single-lane bytes
constexpr std::size_t maxEdges = 64;

std::array<std::uint32_t, maxEdges> edges{};

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("QSPI|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("QSPI|CHECK|{}|FAIL", what);
    }
}

bool csHigh() { return get<0>(apply(read(HW::QspiCs{}))); }

// Turn the transport until its asynchronous frame is over (idle or failed), bounded.
void finish(Clock::duration bound) {
    auto const deadline = Clock::now() + bound;
    while(!Qspi::idle() && !Qspi::failed() && Clock::now() < deadline) { Qspi::turn(); }
}

struct Captured {
    std::size_t got;     // edges the sampler saw while the frame ran
    bool        extra;   // more than expected
};

// Arm the sampler for `expected` edges, run the frame, wait for it to end, read what came.
template<typename Frame>
Captured capture(std::size_t expected,
                 Frame       frame) {
    Sampler::setEnabled(false);
    Sampler::clearFifos();
    Sampler::restart();
    edges.fill(0);
    Dma::start<samplerCh,
               Kvasir::DMA::ChannelConfig{.priority       = Dma::Priority::low,
                                          .trigger        = Sampler::rxDmaTrigger<Dma>(),
                                          .size           = Dma::TransferSize::size32,
                                          .incrementRead  = false,
                                          .incrementWrite = true}>(
      std::bit_cast<std::uint32_t>(edges.data()),
      Sampler::rxFifoAddress,
      expected);
    Sampler::setEnabled(true);
    frame();
    finish(50ms);
    // the last edge is in RAM a few cycles after the transport saw its TX stall
    auto const deadline = Clock::now() + 1ms;
    while(!Dma::ready<samplerCh>() && Clock::now() < deadline) {}
    Captured const c{expected - Dma::remaining<samplerCh>(), Sampler::rxLevel() != 0};
    if(!Dma::ready<samplerCh>()) { (void)Dma::abort<samplerCh>(); }
    Sampler::setEnabled(false);
    return c;
}

// Every edge sampled with SCK high and the chip select low.
bool framed(std::size_t n) {
    for(std::size_t i = 0; i < n; ++i) {
        if((edges[i] & sckBit) == 0 || (edges[i] & csBit) != 0) { return false; }
    }
    return true;
}

// `bytes` single-lane on D0 from edge `first` on, MSB first.
bool singleLane(std::size_t                   first,
                std::span<std::uint8_t const> bytes) {
    for(std::size_t i = 0; i < bytes.size(); ++i) {
        for(unsigned bit = 0; bit < 8; ++bit) {
            auto const want = (static_cast<unsigned>(bytes[i]) >> (7U - bit)) & 1U;
            if((edges[first + 8 * i + bit] & d0Bit) != want) { return false; }
        }
    }
    return true;
}

// `bytes` on four lanes from edge `first` on: the high nibble first, its MSB on D3.
bool quadLane(std::size_t                   first,
              std::span<std::uint8_t const> bytes) {
    for(std::size_t i = 0; i < bytes.size(); ++i) {
        auto const b = static_cast<std::uint32_t>(bytes[i]);
        if((edges[first + 2 * i] & lanesM) != (b >> 4U)
           || (edges[first + 2 * i + 1] & lanesM) != (b & 0xFU))
        {
            return false;
        }
    }
    return true;
}

// One frame's sampler verdict: as many edges as expected, all framed, and `content` true.
bool frameRight(Captured const&  c,
                std::size_t      expected,
                bool             content,
                std::string_view what) {
    if(c.got != expected || c.extra) {
        UC_LOG_W("QSPI|{}: {} edges sampled{}, expected {}",
                 what,
                 c.got,
                 std::string_view{c.extra ? " and more" : ""},
                 expected);
        // what the wire did: the first edges, and those past the expected count (bit 0 D0 .. bit 5 CS) - how the stale
        // byte after a failed payload showed (README)
        UC_LOG_W("QSPI|{}: first edges {:#04x} {:#04x} {:#04x} {:#04x}",
                 what,
                 edges[0],
                 edges[1],
                 edges[2],
                 edges[3]);
        while(auto const w = Sampler::tryPop()) {
            UC_LOG_W("QSPI|{}: edge past the frame {:#04x}", what, *w);
        }
        return false;
    }
    if(!framed(expected)) {
        UC_LOG_W("QSPI|{}: an edge outside the chip select", what);
        return false;
    }
    return content;
}

template<typename... Bs>
constexpr auto bytes(Bs... b) {
    return std::array<std::uint8_t, sizeof...(Bs)>{static_cast<std::uint8_t>(b)...};
}

template<std::size_t N>
constexpr std::array<std::byte,
                     N>
asBytes(std::array<std::uint8_t,
                   N> const& a) {
    std::array<std::byte, N> r{};
    for(std::size_t i = 0; i < N; ++i) { r[i] = static_cast<std::byte>(a[i]); }
    return r;
}

// a command with four parameters: 02h, 00h, 2Ah, 00h, then the parameters, all on D0
void command(std::string_view what) {
    constexpr auto params = asBytes(bytes(0x00, 0x10, 0x01, 0xC5));
    bool           sent   = false;
    auto const     c      = capture(64, [&] { sent = Qspi::writeCommand(0x2A, params); });
    auto const     wire   = bytes(0x02, 0x00, 0x2A, 0x00, 0x00, 0x10, 0x01, 0xC5);
    judge(sent && frameRight(c, 64, singleLane(0, wire), "command"), what);
}

// 16 bytes of pixels (before and after the read): the header single-lane (32h, 00h, 2Ch, 00h), the
// payload on four lanes
constexpr auto pixels = bytes(0x12,
                              0x34,
                              0x56,
                              0x78,
                              0x9A,
                              0xBC,
                              0xDE,
                              0xF0,
                              0x0F,
                              0xED,
                              0xCB,
                              0xA9,
                              0x87,
                              0x65,
                              0x43,
                              0x21);

// the DMA reads the payload while the frame runs: it stays where it is (flash)
constexpr auto pixelBytes = asBytes(pixels);

void checkPixels(std::string_view what) {
    auto const c = capture(32 + 2 * pixels.size(), [] { Qspi::writePixels(pixelBytes); });
    judge(Qspi::idle()
            && frameRight(c,
                          32 + 2 * pixels.size(),
                          singleLane(0, bytes(0x32, 0x00, 0x2C, 0x00)) && quadLane(32, pixels),
                          "pixels"),
          what);
}

// a colour fill, continued (RAMWRC 3Ch): one 16-bit word reread by the DMA, eight pixels
void fill() {
    constexpr std::size_t count = 8;
    auto const c = capture(32 + 4 * count, [] { Qspi::fillPixels(0xF8, 0x1F, count, true); });
    std::array<std::uint8_t, 2 * count> want{};
    for(std::size_t i = 0; i < count; ++i) {
        want[2 * i]     = 0xF8;
        want[2 * i + 1] = 0x1F;
    }
    judge(Qspi::idle()
            && frameRight(c,
                          32 + 4 * count,
                          singleLane(0, bytes(0x32, 0x00, 0x3C, 0x00)) && quadLane(32, want),
                          "fill"),
          "fillPixels(0xF8, 0x1F, 8, continuation): 32h 00h 3Ch 00h, then F 8 1 F per pixel");
}

// a register read the Sitronix way (0Bh, one dummy byte): the responder drives the 31 bits after the read's first
// edge - seven of the dummy byte, then the reply
constexpr auto          reply     = bytes(0x5A, 0xC3, 0x81);
constexpr std::uint32_t dummyBits = 0b1011001U;   // the dummy byte's last seven bits
constexpr std::uint32_t driven = (dummyBits << 25U) | (std::uint32_t{reply[0]} << 17U)
                               | (std::uint32_t{reply[1]} << 9U) | (std::uint32_t{reply[2]} << 1U);
constexpr std::uint32_t drivenBits = 31;

void readBack() {
    Responder::push(drivenBits - 1);
    Responder::push(driven);
    std::array<std::byte, reply.size()> got{};
    bool                                read = false;
    auto const c = capture(64, [&] { read = Qspi::readRegister(0x0B, 0x04, 1, got); });
    // the read's bits on the wire: edges 33..63 are the responder's (edge 32 samples before it drives)
    bool onWire = true;
    for(std::uint32_t i = 0; i < drivenBits; ++i) {
        auto const want = (driven >> (31U - i)) & 1U;
        if((edges[33 + i] & d0Bit) != want) { onWire = false; }
    }
    bool const replyRight = got[0] == std::byte{reply[0]} && got[1] == std::byte{reply[1]}
                         && got[2] == std::byte{reply[2]};
    UC_LOG_I("QSPI|read 0Bh 04h, one dummy byte: {:#04x} {:#04x} {:#04x}",
             static_cast<unsigned>(got[0]),
             static_cast<unsigned>(got[1]),
             static_cast<unsigned>(got[2]));
    // the lanes released for the read: D1..D3 have pull-ups (main), so once `set pindirs, 0` lets go of them they read
    // high; still driven they would stay at the header's 0 (OUT writes zeroes past its bit count: RP2040 datasheet
    // 3.4.5.2, md l.18361; RP2350 md l.46878). The last 16 read edges, 3.2 us after the release (50..86 kOhm and the
    // pad: RP2040 md l.34021, RP2350 md l.75759). D0 is the responder's, so it shows nothing here
    bool released = true;
    for(std::size_t i = 48; i < 64; ++i) {
        if((edges[i] & (lanesM & ~d0Bit)) != (lanesM & ~d0Bit)) { released = false; }
    }
    judge(read && frameRight(c, 64, singleLane(0, bytes(0x0B, 0x00, 0x04, 0x00)) && onWire, "read"),
          "readRegister(0Bh, 04h, 1 dummy): the header, 32 read edges, D0 driven by the responder");
    judge(read && released, "readRegister released the lanes: D1..D3 float up to their pull-ups");
    judge(read && replyRight, "readRegister returned the reply after the dummy byte: 5A C3 81");
}

// A time in microseconds to the nearest whole one (halves away from zero), at compile time.
consteval std::int64_t nearestUs(double us) {
    return static_cast<std::int64_t>(us + (us < 0 ? -0.5 : 0.5));
}

// readBaudRate: a 64-byte read (one dummy byte), header to last edge, against the time its 552 clock periods take. The
// responder is not armed (it waits in its `pull`): D0 floats, the bytes are not looked at
void readRate() {
    constexpr std::size_t        bytes    = 64;
    constexpr std::uint64_t      periods  = 32 + 8 * (1 + bytes);
    constexpr double             sckHz    = double{HW::clockSpeedValue} / (2.0 * Qspi::readDiv);
    constexpr auto               expected = nearestUs(double{periods} * 1.0e6 / sckHz);
    std::array<std::byte, bytes> got{};
    auto const                   t0   = Clock::now();
    bool const                   read = Qspi::readRegister(0x0B, 0x04, 1, got);
    auto const                   took
      = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0).count();
    UC_LOG_I("QSPI|a {}-byte read at {} Hz: {} us, {} us expected",
             bytes,
             Qspi::readHz,
             took,
             expected);
    judge(read && took >= expected && took <= expected + expected / 50 + 20,
          "a 64-byte readRegister takes what readBaudRate says (at most 2 % + 20 us more)");
}

// the bus rate: a long fill, header to last edge, against the time 16 416 clock periods take
void rate() {
    constexpr std::size_t   count    = 4096;
    constexpr std::uint64_t periods  = 32 + 4 * count;
    constexpr double        sckHz    = double{HW::clockSpeedValue} / (2.0 * Qspi::writeDiv);
    constexpr auto          expected = nearestUs(double{periods} * 1.0e6 / sckHz);
    auto const              t0       = Clock::now();
    Qspi::fillPixels(0x00, 0x00, count);
    finish(50ms);
    auto const took
      = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0).count();
    UC_LOG_I("QSPI|{} pixels at {} Hz: {} us, {} us expected",
             count,
             Qspi::writeHz,
             took,
             expected);
    judge(Qspi::idle() && took >= expected && took <= expected + expected / 50 + 20,
          "a 4096-pixel fill takes what baudRate says (at most 2 % + 20 us more)");
}

// a payload whose machine stops under it: failed after the timeout, link() absent until clearError()
void stall() {
    auto const t0 = Clock::now();
    Qspi::fillPixels(0x00, 0x00, 4096);
    Qspi::Sm::setEnabled(
      false);   // the fault: the transport's machine stops, the DMA never finishes
    finish(100ms);
    auto const took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0);
    UC_LOG_I("QSPI|stalled payload: {} after {}",
             std::string_view{Qspi::failed() ? "failed" : "not failed"},
             took);
    judge(Qspi::failed() && took >= HW::QspiConfig::timeout && took < HW::QspiConfig::timeout + 5ms,
          "a stalled payload fails after Config::timeout (20 ms)");
    judge(Qspi::link() == Kvasir::Link::absent && csHigh(),
          "failed: link() absent, the chip select released");
    Qspi::clearError();
    judge(Qspi::idle() && Qspi::link() == Kvasir::Link::answering,
          "clearError(): idle, link() answering");
}

void round() {
    command("writeCommand(2Ah, 4 params): 02h 00h 2Ah 00h + params on D0, every edge inside CS");
    checkPixels(
      "writePixels(16 bytes): 32h 00h 2Ch 00h on D0, then the bytes on D0..D3, high nibble first");
    fill();
    readBack();
    checkPixels("writePixels after the read: the four lanes drive again");
    readRate();
    rate();
    stall();
    command("writeCommand after clearError(): the next frame is right");
    judge(Qspi::link() == Kvasir::Link::answering && csHigh(),
          "between frames: link() answering, CS high");
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    // the responder drives D0 through its SET/OUT mapping, one pin at D0 (see ResponderSm)
    {
        using R                    = Responder::SmRegs;
        constexpr unsigned d0Index = static_cast<unsigned>(Kvasir::Io::pinNumber(HW::QspiD0{}));
        apply(write(R::PINCTRL::set_base, Kvasir::Register::value<d0Index>()),
              write(R::PINCTRL::set_count, Kvasir::Register::value<1U>()),
              write(R::PINCTRL::out_base, Kvasir::Register::value<d0Index>()),
              write(R::PINCTRL::out_count, Kvasir::Register::value<1U>()));
        Responder::setEnabled(true);
    }

    // pull-ups on D1..D3 (PADS_BANK0 GPIOx.PUE, bit 3: RP2040 datasheet Table 346, md l.16859; RP2350 Table 885 ff., md
    // l.41279; the transport left them without a pull): a lane the read releases floats up, the sampler sees it. A
    // driven lane does not care
    {
        using Pads = Kvasir::Peripheral::PADS_BANK0::Registers<>;
        apply(set(Pads::GPIO<Kvasir::Io::pinNumber(HW::QspiD1{})>::PAD::pue),
              set(Pads::GPIO<Kvasir::Io::pinNumber(HW::QspiD2{})>::PAD::pue),
              set(Pads::GPIO<Kvasir::Io::pinNumber(HW::QspiD3{})>::PAD::pue));
    }

    UC_LOG_I(
      "184_pio_qspi: PioQspi on PIO{} SM{}, D0..D3 GPIO{}..{}, SCK GPIO{}, CS GPIO{}; write {} Hz, "
      "read {} Hz; "
      "sampler PIO{} SM{}, responder PIO{} SM{}",
      HW::QspiConfig::pioInstance,
      HW::QspiConfig::smInstance,
      Kvasir::Io::pinNumber(HW::QspiD0{}),
      Kvasir::Io::pinNumber(HW::QspiD3{}),
      Kvasir::Io::pinNumber(HW::QspiSck{}),
      Kvasir::Io::pinNumber(HW::QspiCs{}),
      Qspi::writeHz,
      Qspi::readHz,
      HW::SamplerSm::pioInstance,
      HW::SamplerSm::smInstance,
      HW::ResponderSm::pioInstance,
      HW::ResponderSm::smInstance);

    HW::Every<Clock> tick{1s};
    while(true) {
        if(tick.due()) {
            apply(toggle(HW::Pin::led{}));
            round();
            UC_LOG_I("QSPI|DONE|ok={}|fail={}", ok, fail);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
