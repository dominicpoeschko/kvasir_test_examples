// 208_w5500_pio_spi_probe: how fast does the W5500 answer a PIO SPI master that takes its MISO sample where it likes?
//
// The PL022 read the W5500's VERSIONR wrong at 50 MHz on this board (wiznet 2026-08-04: 134 instead of 4, at 8 and
// 12 mA), so the wired link runs at 41.67 MHz. The chip drives MISO at most 5 ns after a falling edge and holds it
// until the next one (TOV / TOH, W5500 datasheet 1.1.0, 5.5.4, md l.1944-1945); the pads and the wiring add to that.
// A PIO machine can sample anywhere in the bit, so this measures which sample points read the chip right.
//
// What it shows
//   - an SPI mode 0 master in three loops: "early" and "late" at three machine cycles a bit (the `jmp` closing the
//     loop carries the rising edge, no wrap), "fast" at two (the program's wrap); entered with
//     restartAt(Program::offset(...)). "early" samples MISO the cycle after the falling edge, "late" two after it,
//     "fast" on the rising edge's cycle - each with the input synchroniser on and bypassed (INPUT_SYNC_BYPASS,
//     switched for MISO at run time: it is the instance's, not the machine's; it "adds two cycles of latency",
//     RP2350 datasheet 11.5.6.3, md l.47919)
//   - a frame is 16 bytes, four FIFO words each way pushed before the start, so the machine never stalls mid-frame (a
//     stalled `out` still drives its falling edge, a stalled `in` samples late)
//   - the rates from the divider at run time: 12.5 MHz (the baseline), 25 / 37.5, 50 / 75 MHz at 150 MHz
//   - the W5500 itself: VERSIONR (0x0039, reads 4: datasheet 3.1, md l.1291-1293), and a 264-byte pattern written
//     into socket 0's TX buffer (block 00010, control 0x14 / 0x10: 2.2, md l.423-434) at 12.5 MHz and read back in
//     12-byte frames, lined up at the bit offset with the fewest errors (the offset says which bit slot the sample
//     landed in); a second pattern written at 50 MHz and read back at 12.5 MHz judges MOSI
//
// Expected log: one PIOSPI line per configuration, then PIOSPI|VERDICT with the fastest clean rate; every 10 s.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace HW {
struct PinConfig : PinConfigBase {
    // CS idles high (no frame), RSTn high (the W5500 runs; it has its own pull-up, the pad's default is a pull-down)
    static constexpr auto initStepPinConfig = list(makeOutput(Pin::led{}),
                                                   makeOutputInitHigh(Pin::eth_cs{}),
                                                   makeOutputInitHigh(Pin::eth_rst{}));
};
}   // namespace HW

// SPI mode 0, MSB first: SCK idles low, MOSI changes on the falling edge, the W5500 latches it on the rising edge and
// drives MISO after the falling edge (datasheet 2.1, md l.347). Three cycles a bit.
struct ProbeProgram : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.sideSet(1);   // SCK
    // early: low two cycles, high one; MISO sampled the cycle after the falling edge
    a.label("early");
    a.out(Out::pins, 1).side(0);   // falling edge, MOSI = the bit
    a.in(In::pins, 1).side(0);     // MISO
    a.jmp("early").side(1);        // rising edge
    // late: low one cycle, high two; MISO sampled two cycles after the falling edge. Entered at `late`, so the frame
    // starts with a falling edge and not with a rising one under CS.
    a.label("lateIn");
    a.in(In::pins, 1).side(1);   // MISO
    a.label("late");
    a.out(Out::pins, 1).side(0);   // falling edge, MOSI = the bit
    a.jmp("lateIn").side(1);       // rising edge
    // fast: two cycles a bit, one low and one high, as the program's wrap; MISO sampled on the rising edge's cycle
    a.label("fast");
    a.wrapTarget();
    a.out(Out::pins, 1).side(0);   // falling edge, MOSI = the bit
    a.in(In::pins, 1).side(1);     // rising edge and MISO
    a.wrap();
})> {};

namespace HW {
struct ProbeSmConfig {
    static constexpr auto     clockSpeed    = HW::clockSpeedValue;
    static constexpr auto     pioInstance   = 0;
    static constexpr auto     smInstance    = 0;
    static constexpr double   clockDiv      = 1.0;
    static constexpr auto     sidesetPins   = brigand::list<Pin::eth_sck>{};
    static constexpr auto     outPins       = brigand::list<Pin::eth_mosi>{};
    static constexpr auto     inPins        = brigand::list<Pin::eth_miso>{};
    static constexpr bool     autopull      = true;
    static constexpr unsigned pullThreshold = 32;
    static constexpr bool     outShiftRight = false;   // MSB first
    static constexpr bool     autopush      = true;
    static constexpr unsigned pushThreshold = 32;
    static constexpr bool     inShiftRight  = false;   // the first sample ends in bit 31
    static constexpr auto     driveStrength = Kvasir::Io::DriveStrength::mA8;
    static constexpr bool     slewFast      = true;
    static constexpr bool     startEnabled  = false;   // each frame starts it
};
}   // namespace HW

using Sm = Kvasir::Pio::StateMachine<ProbeProgram, HW::ProbeSmConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         Sm>;

namespace {
constexpr std::size_t frameBytes  = 16;   // four FIFO words: the machine never waits for the CPU
constexpr std::size_t headerBytes = 3;    // address (2), control (1)
constexpr std::size_t chunkBytes
  = 12;   // data per frame, with the last byte spare for the sample offset
constexpr std::size_t patternLen = 264;   // 22 frames
constexpr std::size_t maxOffset  = 3;     // sample offsets (in bits) tried when lining the reply up

using Frame = std::array<std::uint8_t, frameBytes>;

static_assert(headerBytes + chunkBytes + 1 == frameBytes,
              "a frame: the header, a chunk, one spare byte");
static_assert(patternLen % chunkBytes == 0,
              "the pattern is whole chunks");
static_assert(frameBytes % 4 == 0 && frameBytes / 4 <= 4,
              "a frame fits the 4-deep FIFOs as 32-bit words");
static_assert(HW::clockSpeedValue == 150'000'000,
              "three cycles a bit at divider 1 is 50 MHz at 150 MHz");

constexpr auto roundPeriod = 10s;
constexpr auto frameBound  = 1ms;   // a 16-byte frame takes 2.6 us at 50 MHz, 10 us at 12.5

constexpr std::uint8_t  controlCommonRead = 0x00;   // block 00000, read, variable length
constexpr std::uint8_t  controlTxBufRead  = 0x10;   // block 00010 (socket 0 TX buffer), read
constexpr std::uint8_t  controlTxBufWrite = 0x14;   // ... write
constexpr std::uint16_t versionr          = 0x0039;
constexpr std::uint8_t  versionValue      = 0x04;

std::uint8_t patternByte(std::size_t  i,
                         std::uint8_t seed) {
    // transitions on every bit position, runs of 0x00 / 0xff and alternating bytes mixed in
    switch(i % 16) {
    case 0:  return 0x00;
    case 1:  return 0xff;
    case 2:  return 0x55;
    case 3:  return 0xaa;
    default: return static_cast<std::uint8_t>((i * 167U) ^ (i >> 3U) ^ seed);
    }
}

void setSyncBypass(bool on) {
    using Regs         = Kvasir::Peripheral::PIO::Registers<HW::ProbeSmConfig::pioInstance>;
    constexpr auto bit = Kvasir::Register::bit<Kvasir::Io::pinNumber(HW::Pin::eth_miso{})>(
      Regs::INPUT_SYNC_BYPASS::FULLREGISTER);
    if(on) {
        apply(Kvasir::Register::atomic(set(bit)));
    } else {
        apply(Kvasir::Register::atomic(clear(bit)));
    }
}

template<double Div>
void setDiv() {
    Sm::setClockDiv<Div>();
}

// One CS frame: 16 bytes out, 128 samples in (sample i in bit 7 - i % 8 of byte i / 8).
bool frame(unsigned     entry,
           Frame const& out,
           Frame&       in) {
    Sm::setEnabled(false);
    Sm::clearFifos();
    Sm::restartAt(entry);
    for(std::size_t w = 0; w < frameBytes / 4; ++w) {
        std::uint32_t const word
          = (std::uint32_t{out[4 * w]} << 24U) | (std::uint32_t{out[4 * w + 1]} << 16U)
          | (std::uint32_t{out[4 * w + 2]} << 8U) | std::uint32_t{out[4 * w + 3]};
        if(!Sm::tryPush(word)) { return false; }
    }
    apply(clear(HW::Pin::eth_cs{}));
    Sm::setEnabled(true);
    std::size_t got      = 0;
    auto const  deadline = Clock::now() + frameBound;
    while(got < frameBytes / 4 && Clock::now() < deadline) {
        if(auto const v = Sm::tryPop()) {
            for(std::size_t b = 0; b < 4; ++b) {
                in[4 * got + b] = static_cast<std::uint8_t>(*v >> (24U - 8U * b));
            }
            ++got;
        }
    }
    apply(set(HW::Pin::eth_cs{}));
    Sm::setEnabled(false);
    if(got != frameBytes / 4) {
        UC_LOG_W("PIOSPI|frame: {} of {} words within {}", got, frameBytes / 4, frameBound);
        return false;
    }
    return true;
}

// The reply byte j, read from the samples starting at bit 24 + offset.
std::uint8_t replyByte(Frame const& in,
                       std::size_t  j,
                       std::size_t  offset) {
    std::uint32_t value = 0;
    for(std::size_t b = 0; b < 8; ++b) {
        std::size_t const bit = headerBytes * 8 + offset + 8 * j + b;
        value = (value << 1U) | ((std::uint32_t{in[bit / 8]} >> (7U - bit % 8U)) & 1U);
    }
    return static_cast<std::uint8_t>(value);
}

Frame header(std::uint16_t address,
             std::uint8_t  control) {
    Frame f{};
    f[0] = static_cast<std::uint8_t>(address >> 8U);
    f[1] = static_cast<std::uint8_t>(address);
    f[2] = control;
    return f;
}

void resetChip() {
    apply(clear(HW::Pin::eth_rst{}));
    auto t = Clock::now() + 1ms;   // TRC: at least 500 us low (datasheet 5.5.2, md l.1897)
    while(Clock::now() < t) {}
    apply(set(HW::Pin::eth_rst{}));
    t = Clock::now() + 5ms;   // TPL: the PLL locks within 1 ms of the release (md l.1898)
    while(Clock::now() < t) {}
}

// Write the pattern (seed) into the TX buffer with the given entry, at the divider already set.
bool writePattern(unsigned     entry,
                  std::uint8_t seed) {
    for(std::size_t a = 0; a < patternLen; a += chunkBytes) {
        Frame f = header(static_cast<std::uint16_t>(a), controlTxBufWrite);
        for(std::size_t j = 0; j < frameBytes - headerBytes; ++j) {
            f[headerBytes + j] = patternByte(a + j, seed);
        }
        Frame in{};
        if(!frame(entry, f, in)) { return false; }
    }
    return true;
}

struct Score {
    std::uint32_t versionOk[maxOffset]{};
    std::uint32_t bytesBad[maxOffset]{};
    std::uint32_t timeouts{};
};

constexpr std::uint32_t versionReads  = 200;
constexpr std::uint32_t patternPasses = 10;
constexpr std::uint32_t bytesRead     = patternPasses * patternLen;

Score measure(unsigned     entry,
              std::uint8_t seed) {
    Score s{};
    for(std::uint32_t n = 0; n < versionReads; ++n) {
        Frame in{};
        if(!frame(entry, header(versionr, controlCommonRead), in)) {
            ++s.timeouts;
            continue;
        }
        for(std::size_t k = 0; k < maxOffset; ++k) {
            if(replyByte(in, 0, k) == versionValue) { ++s.versionOk[k]; }
        }
    }
    for(std::uint32_t p = 0; p < patternPasses; ++p) {
        for(std::size_t a = 0; a < patternLen; a += chunkBytes) {
            Frame in{};
            if(!frame(entry, header(static_cast<std::uint16_t>(a), controlTxBufRead), in)) {
                ++s.timeouts;
                continue;
            }
            for(std::size_t k = 0; k < maxOffset; ++k) {
                for(std::size_t j = 0; j < chunkBytes; ++j) {
                    if(replyByte(in, j, k) != patternByte(a + j, seed)) { ++s.bytesBad[k]; }
                }
            }
        }
    }
    return s;
}

std::size_t bestOffset(Score const& s) {
    std::size_t best = 0;
    for(std::size_t k = 1; k < maxOffset; ++k) {
        if(s.bytesBad[k] < s.bytesBad[best]
           || (s.bytesBad[k] == s.bytesBad[best] && s.versionOk[k] > s.versionOk[best]))
        {
            best = k;
        }
    }
    return best;
}

struct Variant {
    std::string_view name;
    unsigned         entry;
    bool             bypass;
    unsigned         cyclesPerBit;
};

constexpr std::array variants{
  Variant{  "early sync", ProbeProgram::offset("early"), false, 3},
  Variant{"early bypass", ProbeProgram::offset("early"),  true, 3},
  Variant{   "late sync",  ProbeProgram::offset("late"), false, 3},
  Variant{ "late bypass",  ProbeProgram::offset("late"),  true, 3},
  Variant{   "fast sync",  ProbeProgram::offset("fast"), false, 2},
  Variant{ "fast bypass",  ProbeProgram::offset("fast"),  true, 2},
};

// The bit rate of a variant at a divider, in kHz.
constexpr unsigned kHzOf(unsigned divider,
                         unsigned cyclesPerBit) {
    return static_cast<unsigned>(HW::clockSpeedValue / 1000U / divider / cyclesPerBit);
}

// The baseline everything is judged against: 12.5 MHz, the early sample with the synchroniser.
constexpr unsigned baseEntry = ProbeProgram::offset("early");

bool round() {
    resetChip();
    setSyncBypass(false);
    setDiv<4.0>();
    if(!writePattern(baseEntry, 0x00)) {
        UC_LOG_E("PIOSPI|CHECK|pattern written at 12.5 MHz|FAIL (frame timed out)");
        return false;
    }
    Score const base = measure(baseEntry, 0x00);
    auto const  bk   = bestOffset(base);
    bool const  sane
      = base.timeouts == 0 && base.bytesBad[bk] == 0 && base.versionOk[bk] == versionReads;
    UC_LOG_I("PIOSPI|{} kHz|early sync|offset {}|version {}/{}|bytes bad {}/{}|timeouts {}",
             kHzOf(4, 3),
             bk,
             base.versionOk[bk],
             versionReads,
             base.bytesBad[bk],
             bytesRead,
             base.timeouts);
    if(!sane) {
        UC_LOG_E("PIOSPI|CHECK|baseline reads the W5500 back clean|FAIL");
        return false;
    }

    unsigned fastestClean = 0;
    for(unsigned const divider : {2U, 1U}) {
        for(auto const& v : variants) {
            setSyncBypass(v.bypass);
            if(divider == 2) {
                setDiv<2.0>();
            } else {
                setDiv<1.0>();
            }
            Score const s = measure(v.entry, 0x00);
            auto const  k = bestOffset(s);
            bool const  clean
              = s.timeouts == 0 && s.bytesBad[k] == 0 && s.versionOk[k] == versionReads;
            unsigned const kHz = kHzOf(divider, v.cyclesPerBit);
            if(clean && kHz > fastestClean) { fastestClean = kHz; }
            UC_LOG_I("PIOSPI|{} kHz|{}|offset {}|version {}/{}|bytes bad {}/{}|timeouts {}|{}",
                     kHz,
                     v.name,
                     k,
                     s.versionOk[k],
                     versionReads,
                     s.bytesBad[k],
                     bytesRead,
                     s.timeouts,
                     std::string_view{clean ? "clean" : "ERRORS"});
        }
    }

    // MOSI at 50 MHz: written by the early variant (setup 13.3 ns before the rising edge), read back at 12.5 MHz
    setSyncBypass(false);
    setDiv<1.0>();
    bool const written = writePattern(baseEntry, 0x5a);
    setDiv<4.0>();
    Score const w  = measure(baseEntry, 0x5a);
    auto const  wk = bestOffset(w);
    UC_LOG_I("PIOSPI|written at {} kHz, read at {}|bytes bad {}/{}|{}",
             kHzOf(1, 3),
             kHzOf(4, 3),
             w.bytesBad[wk],
             bytesRead,
             std::string_view{written && w.bytesBad[wk] == 0 ? "clean" : "ERRORS"});

    // the PL022 read this W5500 wrong at 50 MHz (wiznet 2026-08-04); 41.67 MHz is the wired link's rate
    UC_LOG_I("PIOSPI|VERDICT|fastest clean read: {} kHz|beyond the PL022's 41670: {}",
             fastestClean,
             std::string_view{fastestClean > 41'670 ? "yes" : "no"});
    return true;
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "208_w5500_pio_spi_probe: PIO0 SM0 as the W5500's SPI master (SCK GPIO{}, MOSI GPIO{}, MISO "
      "GPIO{}, "
      "CS GPIO{}), 3 cycles a bit",
      Kvasir::Io::pinNumber(HW::Pin::eth_sck{}),
      Kvasir::Io::pinNumber(HW::Pin::eth_mosi{}),
      Kvasir::Io::pinNumber(HW::Pin::eth_miso{}),
      Kvasir::Io::pinNumber(HW::Pin::eth_cs{}));

    UC_LOG_I("PIOSPI|a round every {}", roundPeriod);
    HW::Every<Clock> tick{roundPeriod};
    bool             first = true;
    while(true) {
        if(first || tick.due()) {
            first = false;
            apply(toggle(HW::Pin::led{}));
            (void)round();
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
