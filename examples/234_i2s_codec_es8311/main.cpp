// 234_i2s_codec_es8311: a tone out of an ES8311 audio codec, muted and unmuted every two seconds. The pins are in
// namespace Pin below.
//
// What it shows
//   - the three things the codec needs: a master clock (Clocks::Output), its registers over I2C (the Es8311Codec
//     description on Kvasir::I2C::Device) and the samples over I2S (a PIO machine fed by DMA)
//   - codec.turn() in the main loop: without it nothing is ever sent to the codec
//   - codec.set<Chip::Volume>() and codec.set<Chip::Mute>(): the codec comes up muted, so it stays silent until told
//     to play
//   - Chip::Status: what the codec's registers really say, read back once a second
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/ClockOutput.hpp>
#include <chip/rp_common/DMA.hpp>
#include <chip/rp_common/I2CQueued.hpp>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Es8311.hpp>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
namespace Pin {
    using Sda  = HW::Gpio<0>;
    using Scl  = HW::Gpio<1>;
    using Dout = HW::Gpio<9>;    // samples to the codec (its DSDIN)
    using Lrck = HW::Gpio<11>;   // driven by the codec
    using Bclk = HW::Gpio<12>;   // driven by the codec
    using Mclk = HW::Gpio<13>;
}   // namespace Pin

// -- 1. the master clock: 48 MHz / (7 + 53248/65536) = 6.144 MHz ------------------------------------------------------

using Mclk = Kvasir::Clocks::Output<Pin::Mclk, Kvasir::Clocks::Source::clkUsb, 7, 53248>;

// -- 2. the codec's registers over I2C --------------------------------------------------------------------------------

struct I2cConfig {
    static constexpr auto clockSpeed     = HW::clockSpeedValue;
    static constexpr auto instance       = 0;
    static constexpr auto sdaPinLocation = Pin::Sda{};
    static constexpr auto sclPinLocation = Pin::Scl{};
    static constexpr auto baudRate       = 100'000;   // slow: a weak pull-up makes slow edges
    static constexpr auto isrPriority    = 3;
};

using I2c = Kvasir::I2C::I2CBehaviorQueued<I2cConfig, Clock, 4, 16>;

// The chip's internal pull-ups on SDA and SCL, for a board without its own (233_i2c_internal_pullup).
template<typename P>
using Pad = Kvasir::Peripheral::PADS_BANK0::Registers<>::GPIO<Kvasir::Io::pinNumber(P{})>::PAD;

constexpr auto enablePullUps = list(set(Pad<Pin::Sda>::pue), set(Pad<Pin::Scl>::pue));

struct I2cPullUps {
    static constexpr auto initStepPeripheryConfig = enablePullUps;
};

// The codec makes BCLK and LRCK from MCLK. No sampleRate given: MCLK / 256 = 24 kHz.
struct CodecConfig : Kvasir::I2C::Chips::Es8311Config {
    static constexpr auto mclk       = Kvasir::Units::hertz(6'144'000);
    static constexpr auto serialRole = Kvasir::I2C::Chips::Es8311Detail::Role::codecMaster;
    static constexpr auto width      = Kvasir::I2C::Chips::Es8311Detail::WordLength::bits16;
    static constexpr auto addr       = Kvasir::I2C::Address7(0x18);
};

using Chip  = Kvasir::I2C::Chips::Es8311Codec<CodecConfig>;
using Codec = Kvasir::I2C::Device<I2c, Clock, Chip>;

// -- 3. the samples over I2S ------------------------------------------------------------------------------------------

// Follows the codec's clocks: one 32-bit word a frame, left slot in the high half. This is Kvasir::Pio::I2sOut's slave
// program with the two clock pins swapped: I2sOut wants LRCK on the GPIO above BCLK, here it is below.
struct I2sProgram : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    constexpr int lrck = 0;
    constexpr int bclk = 1;
    a.wait(1, Wait::pin, lrck);   // find a frame boundary once
    a.wrapTarget();
    a.pull();
    a.wait(0, Wait::pin, lrck);   // the left slot
    a.wait(1, Wait::pin, bclk);   // I2S: the data starts one BCLK after the LRCK edge
    a.set(Set::x, 15);
    a.label("left");
    a.wait(0, Wait::pin, bclk);
    a.out(Out::pins, 1);
    a.wait(1, Wait::pin, bclk);
    a.jmp(Cond::xDec, "left");
    a.wait(1, Wait::pin, lrck);   // the right slot
    a.wait(1, Wait::pin, bclk);
    a.set(Set::x, 15);
    a.label("right");
    a.wait(0, Wait::pin, bclk);
    a.out(Out::pins, 1);
    a.wait(1, Wait::pin, bclk);
    a.jmp(Cond::xDec, "right");
    a.wrap();
})> {};

struct I2sConfig {
    static constexpr auto clockSpeed    = HW::clockSpeedValue;
    static constexpr auto pioInstance   = 0;
    static constexpr auto smInstance    = 0;
    static constexpr auto outPins       = brigand::list<Pin::Dout>{};
    static constexpr auto inPins        = brigand::list<Pin::Lrck, Pin::Bclk>{};
    static constexpr bool outShiftRight = false;   // MSB first
    static constexpr bool joinTx        = true;    // 8 frames of FIFO
};

using I2s = Kvasir::Pio::StateMachine<I2sProgram, I2sConfig>;

struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 8;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

constexpr auto dmaChannel = Dma::Channel::ch0;

// One period of a triangle wave, the same sample in both slots: 24 kHz / 64 = 375 Hz, a quarter of full scale.
constexpr std::size_t period = 64;

alignas(period * sizeof(std::uint32_t)) constexpr auto tone = [] {
    std::array<std::uint32_t, period> frames{};
    for(std::size_t i = 0; i < period; ++i) {
        int const  n      = static_cast<int>(i);
        int const  ramp   = n < 32 ? n - 16 : 48 - n;   // -16 .. 16 .. -15
        auto const sample = static_cast<std::uint16_t>(static_cast<std::int16_t>(ramp * 512));
        frames[i]         = (std::uint32_t{sample} << 16U) | sample;
    }
    return frames;
}();

// The read address wraps at the end of the table (ringBits), so the DMA plays it over and over. Once a second the count
// is used up and the interrupt starts the next second; the FIFO bridges the gap.
constexpr std::uint32_t framesPerRun = 24'000;
constexpr unsigned      toneRingBits = 8;
static_assert(sizeof(tone) == 1U << toneRingBits);

void startTone() {
    Dma::start<dmaChannel,
               Kvasir::DMA::ChannelConfig{.priority       = Dma::Priority::high,
                                          .trigger        = I2s::txDmaTrigger<Dma>(),
                                          .size           = Dma::TransferSize::size32,
                                          .incrementRead  = true,
                                          .incrementWrite = false,
                                          .ringBits       = toneRingBits}>(
      I2s::txFifoAddress,
      tone.data(),
      framesPerRun,
      [] { Dma::rearm<dmaChannel>(framesPerRun); });
}
}   // namespace

// LedPinConfig also releases the pin blocks (IO_BANK0, PADS_BANK0) from reset, which the drivers below need.
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Mclk,
                                         I2c,
                                         I2cPullUps,
                                         Dma,
                                         I2s>;

int main() {
    HW::logBoardBanner();
    UC_LOG_I("234_i2s_codec_es8311: {} at {:#04x}, {}",
             Chip::name,
             Codec::address,
             Chip::sampleRate);

    Codec codec{};
    startTone();

    // Any time, also before the codec answers: the device keeps the value, writes it once the codec is up and writes
    // it again if the codec had to be brought up anew.
    codec.set<Chip::Volume>(Kvasir::I2C::Chips::Es8311Detail::volumeForDb(-20.0));

    bool             muted = true;   // how the codec comes up
    HW::Every<Clock> toggleMute{2s};

    while(true) {
        Startup::run<Kvasir::Hook::MainLoop>();   // the I2C bus, StackProtector
        apply(enablePullUps);                     // a bus recovery in there switches them off
        codec.turn();   // the codec is an object of main's: its turn is main's to call

        if(toggleMute.due()) {
            muted = !muted;
            codec.set<Chip::Mute>(muted ? Chip::Mute::Value::muted : Chip::Mute::Value::playing);
            UC_LOG_I("set muted {}", muted);
        }

        if(codec.fresh<Chip::Status>()) {
            auto const& status = codec.latest<Chip::Status>();
            UC_LOG_I("codec {}: muted {}, volume {:#04x}, DAC powered {}",
                     codec.link(),
                     status.dacMuted(),
                     status.reg32,
                     status.dacPowered());
        }
    }
}

template struct Kvasir::Startup::Start<Startup>;
