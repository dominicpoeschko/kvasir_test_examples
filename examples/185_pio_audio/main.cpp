// 185_pio_audio: the audio pair defender_display drives an ES8311 codec with - a master clock from a PIO machine
// (chip_rp_common pio/ClockOut.hpp) and an I2S transmitter fed by DMA from two buffers (pio/I2sOut.hpp) - on a bare
// board, judged by the chip itself. An I2S master makes BCLK and LRCK, a second I2sOut in the slave role follows them
// on its own data pin (as the RP2350 does when the codec is the master), a PIO on the other block samples LRCK and
// both data lines on every BCLK rising edge, and two PIO edge counters measure MCLK and LRCK over a TIMER gate. Every
// round: the two streams decoded frame by frame, both rates against what the dividers give, ClockOut gated off and
// on, the master stopped and started cleanly (its first frame after start() the first of its buffer), an underrun
// forced. One line per check, then AUDIO|DONE|ok=..|fail=..
//
// What it shows
//   - Pio::ClockOut<Pin, Config>: a square wave on any GPIO from two instructions; AchievedHz (the 16.8 divider as
//     the machine is given it, getDiv), ErrorPpm against outputHz, the tolerance checked at compile time,
//     setEnabled() gating it
//   - Pio::I2sOut<Clock, Bclk, Lrck, Data, Dma, channel, priority, Config> as master: Philips I2S, 16 bits a slot,
//     one 32-bit word a frame (left slot in the high half), LRCK one BCLK ahead of each slot's MSB; the Fill callback
//     refilling the buffer that just went out from the DMA interrupt, the two buffers back to back without a gap;
//     AchievedSampleRate against the measured LRCK; frames(), underrunCount(), start() / stop() / isRunning()
//   - start() after stop() is a clean restart: the sampler, armed before it, sees the new buffer's frames from the first
//     on - none of the up to 8 the stop left in the TX FIFO, no part-sent frame (the driver empties the FIFOs and
//     restarts the machine before its DMA, then enables it)
//   - underrunCount() counts real underruns, the machine's TX-stall flag (FDEBUG.TXSTALL) read at each buffer end: 0 in
//     steady streaming, at least 1 each after the interrupts are held off for 2 ms (three buffers), 0 again after
//   - I2sOut as slave (role = I2sRole::slave): its own data pin, BCLK and LRCK taken from the master's pads as
//     `foreignPads` (the slave program waits on them; the master configures them); no frame while the master stops
//   - two Pio::StateMachine edge counters started in step (startInSync) and a sampler, all on `foreignPads`
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <bit>
#include <chip/rp_common/DMA.hpp>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chip/rp_common/pio/ClockOut.hpp>
#include <chip/rp_common/pio/I2sOut.hpp>
#include <chrono>
#include <core/Special.hpp>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock   = HW::TimerClock;     // 1 us ticks: the counters' gate
using Systick = HW::SystickClock;   // the log's clock (HW::LogClock): listed so it runs

namespace HW {
// BCLK, LRCK and the two data lines are four consecutive GPIOs, so one `in pins, 4` reads them; MCLK next to them.
// Nothing is wired: the PIO reads every pad's input whatever drives it.
inline constexpr int firstAudioPin = 10;
using Bclk        = Gpio<firstAudioPin>;   // LRCK must be the GPIO above BCLK (I2sOut)
using Lrck        = Gpio<firstAudioPin + 1>;
using Dout        = Gpio<firstAudioPin + 2>;   // the master's data
using DoutSlave   = Gpio<firstAudioPin + 3>;   // the slave's data
using Mclk        = Gpio<firstAudioPin + 4>;
using SampledPins = brigand::list<Bclk, Lrck, Dout, DoutSlave>;

// 6.144 MHz, as defender_display gives its ES8311 (kvasir_devices Es8311.hpp's coefficient table has the 48 kHz row):
// clk_sys / (2 x 12.207) on the Feather, / (2 x 10.172) on the Pico
struct MclkConfig {
    static constexpr auto clockSpeed  = clockSpeedValue;
    static constexpr auto pioInstance = 0;
    static constexpr auto smInstance  = 0;
    static constexpr auto outputHz    = 6'144'000;
};

inline constexpr auto sampleRateValue = 48'000;
inline constexpr auto frames          = 32;   // a buffer: 0.67 ms at 48 kHz, two of them a stream

struct MasterConfig {
    static constexpr auto clockSpeed    = clockSpeedValue;
    static constexpr auto pioInstance   = 0;
    static constexpr auto smInstance    = 1;
    static constexpr auto sampleRate    = sampleRateValue;
    static constexpr auto bufferFrames  = frames;
    static constexpr auto programOffset = 2;   // behind ClockOut's two instructions
};

struct SlaveConfig {
    static constexpr auto clockSpeed  = clockSpeedValue;
    static constexpr auto pioInstance = 0;
    static constexpr auto smInstance  = 2;
    static constexpr auto sampleRate
      = sampleRateValue;   // the buffer maths only: the master's clocks decide
    static constexpr auto bufferFrames = frames;
    static constexpr auto role         = Kvasir::Pio::I2sRole::slave;
    static constexpr auto programOffset
      = MasterConfig::programOffset + Kvasir::Pio::I2sOutMasterProgram::instructions.size();
    // the master's pads: the slave program waits on them, the master configures them
    static constexpr auto foreignPads = brigand::list<Bclk, Lrck>{};
};
}   // namespace HW

// ch0, ch1: the two streams (a completion callback each: the buffer swap); ch2: the sampler into RAM
struct DmaConfig {
    static constexpr auto numberOfChannels     = 3;
    static constexpr auto callbackFunctionSize = 8;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

using MasterClock = Kvasir::Pio::ClockOut<HW::Mclk, HW::MclkConfig>;
using Master      = Kvasir::Pio::I2sOut<Clock,
                                        HW::Bclk,
                                        HW::Lrck,
                                        HW::Dout,
                                        Dma,
                                        Dma::Channel::ch0,
                                        Dma::Priority::high,
                                        HW::MasterConfig>;
using Slave       = Kvasir::Pio::I2sOut<Clock,
                                        HW::Bclk,
                                        HW::Lrck,
                                        HW::DoutSlave,
                                        Dma,
                                        Dma::Channel::ch1,
                                        Dma::Priority::high,
                                        HW::SlaveConfig>;

static_assert(HW::SlaveConfig::programOffset + Kvasir::Pio::I2sOutSlaveProgram::instructions.size()
                <= 32,
              "ClockOut, the master and the slave program share PIO0's 32 instructions");

// X counts down once per rising edge; it starts at ~0, so ~X is the number of edges (92_pio_foreign_pad).
struct EdgeCounter : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.label("edge");
    a.wait(0, Wait::pin, 0);
    a.wait(1, Wait::pin, 0);
    a.jmp(Cond::xDec, "edge");
})> {};

// Four pins a BCLK rising edge - BCLK, LRCK, the master's data, the slave's - as one nibble; eight nibbles a word
// (autopush at 32, shifting right: the first sample in bits 3..0). The receiver's sampling edge.
struct BclkSampler : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.wait(0, Wait::pin, 0);   // BCLK low
    a.wait(1, Wait::pin, 0);   // BCLK rises
    a.in(In::pins, 4);         // BCLK, LRCK, DOUT, DOUT of the slave
})> {};

namespace HW {
struct SamplerSm {
    static constexpr auto     clockSpeed    = clockSpeedValue;
    static constexpr auto     pioInstance   = 1;
    static constexpr auto     smInstance    = 0;
    static constexpr double   clockDiv      = 1.0;
    static constexpr auto     inPins        = SampledPins{};
    static constexpr auto     foreignPads   = SampledPins{};
    static constexpr bool     autopush      = true;
    static constexpr unsigned pushThreshold = 32;
    static constexpr bool     inShiftRight  = true;
    static constexpr bool     joinRx        = true;
    static constexpr bool     startEnabled  = false;   // each capture starts it
};

template<typename Pin, unsigned Sm>
struct CounterSm {
    static constexpr auto   clockSpeed    = clockSpeedValue;
    static constexpr auto   pioInstance   = 1;
    static constexpr auto   smInstance    = Sm;
    static constexpr auto   programOffset = BclkSampler::instructions.size();
    static constexpr double clockDiv      = 1.0;
    static constexpr auto   inPins        = brigand::list<Pin>{};
    static constexpr auto   foreignPads   = brigand::list<Pin>{};
    static constexpr bool   startEnabled  = false;   // each gate starts them
};
}   // namespace HW

using Sampler   = Kvasir::Pio::StateMachine<BclkSampler, HW::SamplerSm>;
using CountMclk = Kvasir::Pio::StateMachine<EdgeCounter, HW::CounterSm<HW::Mclk, 1>>;
using CountLrck = Kvasir::Pio::StateMachine<EdgeCounter, HW::CounterSm<HW::Lrck, 2>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Systick,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         MasterClock,
                                         Master,
                                         Slave,
                                         Sampler,
                                         CountMclk,
                                         CountLrck>;

namespace {
using Kvasir::Pio::MovDst;
using Kvasir::Pio::MovOp;
using Kvasir::Pio::MovSrc;
namespace Enc = Kvasir::Pio::Enc;

constexpr auto samplerCh = Dma::Channel::ch2;

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("AUDIO|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("AUDIO|CHECK|{}|FAIL", what);
    }
}

// -- the two streams: a frame counter each, written into the frames as a pattern the decoder can follow -------------

// master frame n: left n, right ~n
constexpr std::uint32_t masterFrame(std::uint32_t n) {
    return ((n & 0xFFFFU) << 16U) | (~n & 0xFFFFU);
}

// slave frame n: left n ^ 5A5Ah, right n + 1000h
constexpr std::uint32_t slaveFrame(std::uint32_t n) {
    return (((n ^ 0x5A5AU) & 0xFFFFU) << 16U) | ((n + 0x1000U) & 0xFFFFU);
}

std::uint32_t masterNext = 0;   // the fills run in the DMA interrupt, nothing else writes these
std::uint32_t slaveNext  = 0;

void fillMaster(std::span<std::uint32_t> frames) {
    for(auto& f : frames) { f = masterFrame(masterNext++); }
}

void fillSlave(std::span<std::uint32_t> frames) {
    for(auto& f : frames) { f = slaveFrame(slaveNext++); }
}

// -- the sampler -----------------------------------------------------------------------------------------------------

constexpr std::size_t captureFrames
  = 160;   // five buffers: four buffer swaps of each stream inside
constexpr std::size_t bitsPerFrame = 32;
constexpr std::size_t words        = captureFrames * bitsPerFrame / 8;

std::array<std::uint32_t, words> samples{};

// BCLK edges into `samples`, the sampler armed before `begin` runs (a stream started there is captured from its first
// edge on); false if the DMA did not finish in time
template<typename F>
bool captureFrom(F begin) {
    Sampler::setEnabled(false);
    Sampler::clearFifos();
    Sampler::restart();
    samples.fill(0);
    Dma::start<samplerCh,
               Kvasir::DMA::ChannelConfig{.priority       = Dma::Priority::low,
                                          .trigger        = Sampler::rxDmaTrigger<Dma>(),
                                          .size           = Dma::TransferSize::size32,
                                          .incrementRead  = false,
                                          .incrementWrite = true}>(
      std::bit_cast<std::uint32_t>(samples.data()),
      Sampler::rxFifoAddress,
      words);
    Sampler::setEnabled(true);
    begin();
    auto const deadline = Clock::now() + 20ms;   // 3.3 ms at 48 kHz
    while(!Dma::ready<samplerCh>() && Clock::now() < deadline) {}
    bool const done = Dma::ready<samplerCh>();
    if(!done) { (void)Dma::abort<samplerCh>(); }
    Sampler::setEnabled(false);
    return done;
}

bool capture() {
    return captureFrom([] {});
}

struct Sample {
    bool bclk, lrck, dout, slave;
};

Sample sampleAt(std::size_t k) {
    auto const n = (samples[k / 8] >> (4U * (k % 8))) & 0xFU;
    return {(n & 1U) != 0, (n & 2U) != 0, (n & 4U) != 0, (n & 8U) != 0};
}

struct Decoded {
    std::size_t frames;     // whole frames after the first LRCK fall
    bool        bclkHigh;   // every sample on a high BCLK
    bool framing;   // LRCK low for L15..L1, high for L0..R1, low for R0: the I2S one-bit delay
    bool masterInOrder;   // consecutive master frames, each its pattern
    bool slaveInOrder;
    std::uint32_t firstMaster, firstSlave;   // the frame counters of the first decoded frame
};

Decoded decode() {
    constexpr std::size_t total = words * 8;
    Decoded               d{0, true, true, true, true, 0, 0};
    for(std::size_t k = 0; k < total; ++k) {
        if(!sampleAt(k).bclk) { d.bclkHigh = false; }
    }
    // the first LRCK fall is a right slot's LSB: a frame begins with the next bit
    std::size_t start = 1;
    while(start < total && !(sampleAt(start - 1).lrck && !sampleAt(start).lrck)) { ++start; }
    ++start;
    std::optional<std::uint32_t> lastM;
    std::optional<std::uint32_t> lastS;
    for(std::size_t f = start; f + bitsPerFrame <= total; f += bitsPerFrame) {
        std::uint32_t m = 0;
        std::uint32_t s = 0;
        for(std::size_t b = 0; b < bitsPerFrame; ++b) {
            auto const x        = sampleAt(f + b);
            bool const lrckHigh = (b >= 15 && b < 31);
            if(x.lrck != lrckHigh) { d.framing = false; }
            m = (m << 1U) | (x.dout ? 1U : 0U);
            s = (s << 1U) | (x.slave ? 1U : 0U);
        }
        auto const nm = m >> 16U;                           // master: left = n
        auto const ns = ((s >> 16U) ^ 0x5A5AU) & 0xFFFFU;   // slave: left = n ^ 5A5Ah
        if(m != masterFrame(nm) || (lastM && nm != ((*lastM + 1U) & 0xFFFFU))) {
            d.masterInOrder = false;
        }
        if(s != slaveFrame(ns) || (lastS && ns != ((*lastS + 1U) & 0xFFFFU))) {
            d.slaveInOrder = false;
        }
        if(!lastM) {
            d.firstMaster = nm;
            d.firstSlave  = ns;
        }
        lastM = nm;
        lastS = ns;
        ++d.frames;
    }
    return d;
}

void streams(std::string_view when) {
    if(!capture()) {
        judge(false, "the sampler saw 5120 BCLK edges within 20 ms");
        return;
    }
    auto const d = decode();
    UC_LOG_I("AUDIO|{}: {} frames decoded, master from frame {}, slave from frame {}",
             when,
             d.frames,
             d.firstMaster,
             d.firstSlave);
    judge(d.bclkHigh && d.framing && d.frames >= captureFrames - 2,
          "I2S framing: 32 BCLKs a frame, LRCK one BCLK ahead of each slot's MSB");
    judge(d.masterInOrder, "master: every frame its pattern, consecutive across four buffer swaps");
    judge(d.slaveInOrder, "slave: every frame its pattern on its own pin, in the master's slots");
}

// -- the counters ----------------------------------------------------------------------------------------------------

template<typename Sm>
void armCounter() {
    Sm::setEnabled(false);
    Sm::restart();
    Sm::clearFifos();
    (void)Sm::execWait(Enc::mov(static_cast<unsigned>(MovDst::x),
                                static_cast<unsigned>(MovOp::invert),
                                static_cast<unsigned>(MovSrc::null)));   // X = ~0
}

template<typename Sm>
std::uint32_t readCounter() {
    (void)Sm::execWait(Enc::mov(static_cast<unsigned>(MovDst::isr),
                                static_cast<unsigned>(MovOp::invert),
                                static_cast<unsigned>(MovSrc::x)));   // ISR = ~X
    (void)Sm::execWait(Enc::push(false, false));                      // push noblock
    return Sm::pop();
}

struct Gate {
    std::uint32_t mclk, lrck;
    std::int64_t  us;   // how long both ran, by the TIMER
};

// Both counters over one gate, started in one CTRL write.
Gate count(Clock::duration gate) {
    armCounter<CountMclk>();
    armCounter<CountLrck>();
    auto const start = Clock::now();
    Kvasir::Pio::startInSync<CountMclk, CountLrck>();
    while(Clock::now() - start < gate) {}
    CountMclk::setEnabled(false);
    CountLrck::setEnabled(false);
    auto const ran
      = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
    return {readCounter<CountMclk>(), readCounter<CountLrck>(), ran};
}

// |measured - hz x us| within `slack` edges
bool near(std::uint32_t measured,
          double        hz,
          std::int64_t  us,
          double        slack) {
    double const expected = hz * static_cast<double>(us) / 1.0e6;
    double const diff     = static_cast<double>(measured) - expected;
    return diff <= slack && diff >= -slack;
}

void rates() {
    auto const g = count(1s);
    UC_LOG_I(
      "AUDIO|1 s gate ({} us): MCLK {} edges ({:.1f} Hz achieved, {:.1f} ppm from {} Hz), LRCK {} "
      "edges "
      "({:.2f} Hz achieved)",
      g.us,
      g.mclk,
      MasterClock::achievedHz,
      MasterClock::errorPpm,
      HW::MclkConfig::outputHz,
      g.lrck,
      Master::achievedSampleRate);
    // the gate's two ends are timed to the microsecond: MCLK within 20 ppm, LRCK within two frames
    judge(near(g.mclk, MasterClock::achievedHz, g.us, MasterClock::achievedHz * 20.0e-6),
          "ClockOut: MCLK at AchievedHz (within 20 ppm)");
    judge(near(g.lrck, Master::achievedSampleRate, g.us, 2.0),
          "I2sOut master: LRCK at AchievedSampleRate (within 2 frames a second)");
}

void gates() {
    MasterClock::setEnabled(false);
    auto const off = count(100ms);
    MasterClock::setEnabled(true);
    auto const on = count(100ms);
    UC_LOG_I("AUDIO|ClockOut gated: {} MCLK edges off, {} on (100 ms each)", off.mclk, on.mclk);
    judge(off.mclk == 0
            && near(on.mclk, MasterClock::achievedHz, on.us, MasterClock::achievedHz * 20.0e-6),
          "ClockOut::setEnabled: no edge while off, the rate back when on");

    auto const sent      = Master::frames();
    auto const slaveFrom = Slave::frames();
    Master::stop();
    auto const stopped   = count(100ms);
    auto const slaveSent = Slave::frames() - slaveFrom;
    bool const wasOff    = !Master::isRunning();
    // start() after stop(): the sampler armed first, so its capture begins with the restarted master's first BCLK edge.
    // The decoder begins after the first LRCK fall, the first frame's last bit: its first frame is the second the new
    // buffer holds - the first fill() of start() writes frame masterNext on - and none of the frames the stop left in
    // the TX FIFO (older ones) comes first
    auto const firstFilled = masterNext;
    bool const captured
      = captureFrom([] { Master::start([](std::span<std::uint32_t> f) { fillMaster(f); }); });
    auto const restarted = decode();
    UC_LOG_I(
      "AUDIO|master started again: first frame decoded {} (the buffer starts at {}), in order {}",
      restarted.firstMaster,
      firstFilled & 0xFFFFU,
      restarted.masterInOrder);
    judge(captured && restarted.masterInOrder
            && restarted.firstMaster == ((firstFilled + 1U) & 0xFFFFU),
          "I2sOut start() after stop(): a clean restart - the new buffer's frames from the first "
          "on, no stale one");
    // The slave kept its place in the frame the master left, and the master began a new one: the slave starts again
    // too (it finds the frame at the master's next LRCK high; I2sOut.hpp, start()) - half a buffer later, so its buffer
    // ends fall between the master's (forcedUnderrun() needs that)
    Clock::delay(std::chrono::microseconds{HW::frames * 1'000'000 / (2 * HW::sampleRateValue)});
    Slave::start([](std::span<std::uint32_t> f) { fillSlave(f); });
    auto const again = count(100ms);
    UC_LOG_I("AUDIO|master stopped: {} LRCK edges in 100 ms, slave {} frames; started again: {}",
             stopped.lrck,
             slaveSent,
             again.lrck);
    judge(sent > 0 && wasOff && stopped.lrck == 0 && Master::isRunning()
            && near(again.lrck, Master::achievedSampleRate, again.us, 2.0),
          "I2sOut stop(): no LRCK, isRunning() false; start(): LRCK at its rate again");
    // without BCLK the slave's machine waits, its DMA stops at a full FIFO: at most the buffer in flight completes
    // (and one more for the race with Slave::frames()), not the 4800 frames 100 ms would be
    judge(slaveSent <= 2U * static_cast<std::uint32_t>(HW::frames),
          "I2sOut slave: no frames while the master's clocks stand still");
}

// An underrun on purpose: the interrupts held off for 2 ms (three buffers of 0.67 ms), so neither DMA channel is
// re-armed and both machines run their TX FIFOs dry. underrunCount() reads FDEBUG.TXSTALL at the next buffer end - "stalled
// on empty TX FIFO during a blocking PULL, or an OUT with autopull enabled" (RP2040 datasheet Table 379 md l.21087,
// RP2350 Table 1040 md l.49747): the master's autopull `out`, the slave's `pull` - so each counts at least one; then
// 100 ms of streaming add none. Held off right after a master buffer end: the slave's end comes half a buffer later
// (gates()), it runs dry first while the master's clocks still run, then the master. Held off anywhere else the master
// may run dry first and stop the clocks - a slave without clocks waits with its FIFO full, no underrun of its own.
void forcedUnderrun() {
    auto const m0 = Master::underrunCount();
    auto const s0 = Slave::underrunCount();
    // right after a master buffer end: its channel re-armed, TRANS_COUNT back up to a whole buffer (a register, read
    // anew each pass - frames() is a counter the interrupt writes, which the loop may keep in a register)
    auto       prev = Master::dmaRemaining();
    auto const by   = Clock::now() + 5ms;
    while(Clock::now() < by) {
        auto const left = Master::dmaRemaining();
        if(left > prev) { break; }
        prev = left;
    }
    {
        Kvasir::Core::IrqGuard const masked{};
        auto const                   until = Clock::now() + 2ms;
        while(Clock::now() < until) {}
    }
    Clock::delay(2ms);   // the delayed buffer ends are counted
    auto const m1    = Master::underrunCount();
    auto const s1    = Slave::underrunCount();
    auto const after = count(100ms);
    auto const m2    = Master::underrunCount();
    auto const s2    = Slave::underrunCount();
    UC_LOG_I(
      "AUDIO|interrupts held off 2 ms: underruns master +{}, slave +{}; the next 100 ms +{}, +{}, "
      "LRCK {} edges",
      m1 - m0,
      s1 - s0,
      m2 - m1,
      s2 - s1,
      after.lrck);
    judge(
      m1 > m0 && s1 > s0 && m2 == m1 && s2 == s1
        && near(after.lrck, Master::achievedSampleRate, after.us, 2.0),
      "underrunCount() counts a real underrun (both machines' TX FIFOs ran dry), none after it");
}

void round() {
    streams("running");
    rates();
    gates();
    streams("after the master's restart");
    // underrunCount(): FDEBUG.TXSTALL at each buffer end (the driver reads and clears it), both since their restart in
    // gates()
    auto const masterUnderruns = Master::underrunCount();
    auto const slaveUnderruns  = Slave::underrunCount();
    UC_LOG_I("AUDIO|master {} frames sent, {} underruns; slave {} frames, {} underruns",
             Master::frames(),
             masterUnderruns,
             Slave::frames(),
             slaveUnderruns);
    judge(masterUnderruns == 0 && slaveUnderruns == 0 && Slave::frames() > 0,
          "no underrun: neither machine found its TX FIFO empty (underrunCount, FDEBUG.TXSTALL)");
    forcedUnderrun();
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "185_pio_audio: MCLK GPIO{} (PIO0 SM0), I2S master BCLK GPIO{} LRCK GPIO{} DOUT GPIO{} "
      "(SM1), slave "
      "DOUT GPIO{} (SM2), {} Hz, {} frames a buffer; sampler and counters on PIO1",
      Kvasir::Io::pinNumber(HW::Mclk{}),
      Kvasir::Io::pinNumber(HW::Bclk{}),
      Kvasir::Io::pinNumber(HW::Lrck{}),
      Kvasir::Io::pinNumber(HW::Dout{}),
      Kvasir::Io::pinNumber(HW::DoutSlave{}),
      HW::sampleRateValue,
      HW::frames);

    // the slave first: it waits for the master's first LRCK high. Each start() fills the TX FIFO before it enables the
    // machine: no stall at the start, every TX stall from here on is an underrun (round())
    Slave::start([](std::span<std::uint32_t> f) { fillSlave(f); });
    Master::start([](std::span<std::uint32_t> f) { fillMaster(f); });

    HW::Every<Clock> tick{2s};
    while(true) {
        if(tick.due()) {
            apply(toggle(HW::Pin::led{}));
            round();
            UC_LOG_I("AUDIO|DONE|ok={}|fail={}", ok, fail);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
