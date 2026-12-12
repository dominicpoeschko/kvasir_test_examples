// 138_pio_dma_all_instances: DMA paced by each PIO instance's own data requests, on PIO0, PIO1
// and PIO2. State machine 0 of every instance runs a pinless loopback (`pull`, `mov isr, osr`,
// `push`); a TX channel paced by the machine's TX DREQ feeds it 256 words, an RX channel paced by
// its RX DREQ drains them into a second buffer. Every second each instance's buffers are compared
// and one CHECK line is logged per instance. RP2350 only: the RP2040 has no PIO2.
//
// What it shows
//   - StateMachine::txDmaTrigger<Dma>() / rxDmaTrigger<Dma>() (chip/rp_common/PioStateMachine.hpp)
//     for every instance: DREQ PIOn_TXm = 8n + m, PIOn_RXm = 8n + 4 + m (RP2350 datasheet 12.6.4.1,
//     Table 1254). Until this example's change every instance other than 0 got PIO1's DREQs, so a
//     PIO2 machine was paced by PIO1's FIFOs; a static_assert below shows PIO2's own
//   - a state machine with no pins at all: a config without setPins/outPins/inPins
//   - PIO2 as a Startup-list peripheral like PIO0 and PIO1 (its reset, program load, start)
//   - self-judging and self-recovering: a mismatch or a transfer that has not finished in 10 ms
//     is a FAIL line with the instance and the first bad index; both channels are aborted, the
//     machine's FIFOs cleared and the machine restarted, and the next round tries again
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <bit>
#include <chip/rp_common/PioStateMachine.hpp>
#include <chip/rp_common/pio/Asm.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <utility>

using namespace std::chrono_literals;

namespace HW {
// clockDiv 4: three instructions a word, twelve cycles, so the DMA has to wait for the machine
// and the pacing is what keeps the FIFOs from over- or underflowing.
template<unsigned Instance>
struct LoopSmConfig {
    static constexpr auto   clockSpeed  = HW::clockSpeedValue;
    static constexpr auto   pioInstance = Instance;
    static constexpr auto   smInstance  = 0;
    static constexpr double clockDiv    = 4.0;
};
}   // namespace HW

using Clock = HW::SystickClock;

// Each word the TX FIFO hands over goes straight back out of the RX FIFO.
struct LoopbackProgram : Kvasir::Pio::Program<Kvasir::Pio::assemble([](Kvasir::Pio::Asm& a) {
    using namespace Kvasir::Pio;
    a.pull();                          // pull block
    a.mov(MovDst::isr, MovSrc::osr);   // mov isr, osr
    a.push();                          // push block
})> {};

using Sm0 = Kvasir::Pio::StateMachine<LoopbackProgram, HW::LoopSmConfig<0>>;
using Sm1 = Kvasir::Pio::StateMachine<LoopbackProgram, HW::LoopSmConfig<1>>;
using Sm2 = Kvasir::Pio::StateMachine<LoopbackProgram, HW::LoopSmConfig<2>>;

// Six channels: TX and RX for each instance, completion polled (no callbacks).
struct DmaConfig {
    static constexpr auto numberOfChannels     = 6;
    static constexpr auto callbackFunctionSize = 0;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

// PIO2's own requests, not PIO1's (8 and 12).
static_assert(Sm2::txDmaTrigger<Dma>() == Dma::TriggerSource::pio2_tx0);
static_assert(Sm2::rxDmaTrigger<Dma>() == Dma::TriggerSource::pio2_rx0);
static_assert(std::to_underlying(Sm1::txDmaTrigger<Dma>()) == 8
              && std::to_underlying(Sm2::txDmaTrigger<Dma>()) == 16
              && std::to_underlying(Sm2::rxDmaTrigger<Dma>()) == 20);

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Sm0,
                                         Sm1,
                                         Sm2>;

namespace {
constexpr std::size_t words   = 256;
constexpr auto        timeout = 10ms;
constexpr auto        period  = 1s;

using Buffer = std::array<std::uint32_t, words>;

// A word names its instance, its round and its index, so a word routed to the wrong instance or
// left over from an earlier round does not compare equal.
constexpr std::uint32_t pattern(unsigned      instance,
                                std::uint32_t round,
                                std::size_t   i) {
    return 0xA500'0000U | (instance << 20U) | ((round & 0xFFU) << 12U)
         | static_cast<std::uint32_t>(i);
}

std::uint32_t ok     = 0;
std::uint32_t failed = 0;

// One loopback of `Sm` with channels `Tx` and `Rx`: start RX first (it waits for its DREQ), then
// TX, wait for both, compare.
template<typename Sm,
         Dma::Channel Tx,
         Dma::Channel Rx>
void loopback(std::uint32_t round,
              Buffer&       sent,
              Buffer&       received) {
    constexpr unsigned instance = Sm::instance;
    for(std::size_t i = 0; i < words; ++i) {
        sent[i]     = pattern(instance, round, i);
        received[i] = 0;
    }

    Dma::start<Rx,
               ::Kvasir::DMA::ChannelConfig{.priority       = Dma::Priority::low,
                                            .trigger        = Sm::template rxDmaTrigger<Dma>(),
                                            .size           = Dma::TransferSize::size32,
                                            .incrementRead  = false,
                                            .incrementWrite = true,
                                            .sniff          = true}>(
      std::bit_cast<std::uint32_t>(received.data()),
      Sm::rxFifoAddress,
      words);
    Dma::start<Tx,
               ::Kvasir::DMA::ChannelConfig{.priority       = Dma::Priority::low,
                                            .trigger        = Sm::template txDmaTrigger<Dma>(),
                                            .size           = Dma::TransferSize::size32,
                                            .incrementRead  = true,
                                            .incrementWrite = false,
                                            .sniff          = true}>(
      Sm::txFifoAddress,
      std::bit_cast<std::uint32_t>(sent.data()),
      words);

    auto const t0       = Clock::now();
    bool       finished = false;
    while(Clock::now() < t0 + timeout) {
        if(Dma::ready<Tx>() && Dma::ready<Rx>()) {
            finished = true;
            break;
        }
    }
    auto const took = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);

    std::size_t good = 0;
    while(good < words && received[good] == sent[good]) { ++good; }

    if(finished && good == words) {
        ++ok;
        UC_LOG_I("PIODMA|CHECK|pio{} loopback|{}/{} words in {}|dreq tx {} rx {}|ok",
                 instance,
                 good,
                 words,
                 took,
                 std::to_underlying(Sm::template txDmaTrigger<Dma>()),
                 std::to_underlying(Sm::template rxDmaTrigger<Dma>()));
        return;
    }

    ++failed;
    if(!finished) {
        UC_LOG_E(
          "PIODMA|CHECK|pio{} loopback|timeout after {}: tx {} rx {} words left, first bad "
          "index {}|FAIL",
          instance,
          took,
          Dma::remaining<Tx>(),
          Dma::remaining<Rx>(),
          good);
    } else {
        UC_LOG_E("PIODMA|CHECK|pio{} loopback|first bad index {}: {:#010x}, expected {:#010x}|FAIL",
                 instance,
                 good,
                 received[good],
                 sent[good]);
    }
    // Recover: stop both channels, empty the machine's FIFOs and start it at its first
    // instruction again. The next round runs on a clean machine.
    if(!Dma::abort<Tx, Rx>()) { UC_LOG_E("PIODMA|pio{}|a channel did not come to rest", instance); }
    Sm::setEnabled(false);
    Sm::clearFifos();
    Sm::restart();
    Sm::setEnabled(true);
}

Buffer sent{};
Buffer received{};
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "138_pio_dma_all_instances: {} words through SM0 of PIO0, PIO1 and PIO2, DMA paced by "
      "each instance's own DREQs, every {}",
      words,
      period);

    HW::Every<Clock> tick{period};
    std::uint32_t    round = 0;

    while(true) {
        if(tick.due()) {
            ++round;
            apply(set(HW::Pin::led{}));
            loopback<Sm0, Dma::Channel::ch0, Dma::Channel::ch1>(round, sent, received);
            loopback<Sm1, Dma::Channel::ch2, Dma::Channel::ch3>(round, sent, received);
            loopback<Sm2, Dma::Channel::ch4, Dma::Channel::ch5>(round, sent, received);
            apply(clear(HW::Pin::led{}));
            UC_LOG_I("PIODMA|DONE|ok={}|failed={}", ok, failed);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
