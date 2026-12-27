// 245_dma_bus_error: a DMA bus error is an error, not a finished transfer. The DMA is given an address it cannot read,
// once as a plain copy and once as the source of a UART frame: the channel halts, the program sees it, and the next
// transfer on the same channel is right again. Judges itself: one line per check, then DMAERR|DONE|ok=..|fail=..
//
// What it shows
//   - DmaBase::busError<Channel>() (chip/rp_common/DMA.hpp): asked after the completion callback, which runs for a bus
//     error too, and before abort(), which clears it; ready() stays false until then
//   - DmaBase::abort<Channel>() makes the channel usable again, busErrors() counts what it cleared
//   - Kvasir::UART::UartBehavior: a frame whose DMA met a bus error ends as `failed` at its deadline, counted in
//     txTimeouts(), also when most of it was sent; the next send() goes out
//   - the PL011's own loopback (UARTCR.LBE): what the UART sends comes back without a wire
//
// The address: the SIO at 0xd0000000, "not visible from the DMA bus ports as it is tightly coupled to the processors"
// (RP2350 datasheet 12.6.7; RP2040 2.3.1 says the same), and the end of the SRAM, behind which nothing answers.
#include "Board.hpp"
#include "Units.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chip/rp_common/UART.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace HW {
struct UartConfig {
    static constexpr auto clockSpeed = clockSpeedValue;

    static constexpr auto instance      = Board::uartInstance;
    static constexpr auto txPinLocation = Pin::uart_tx{};
    static constexpr auto rxPinLocation = Pin::uart_rx{};
    static constexpr auto baudRate      = 115'200;
    static constexpr auto dataBits      = Kvasir::Hal::Uart::DataBits::bits8;
    static constexpr auto parity        = Kvasir::Hal::Uart::Parity::none;
    static constexpr auto stopBits      = Kvasir::Hal::Uart::StopBits::stop1;
    static constexpr auto isrPriority   = 3;
};
}   // namespace HW

// ch0: the UART; ch1: the plain copy
struct DmaConfig {
    static constexpr auto numberOfChannels     = 2;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma  = Kvasir::DMA::DmaBase<DmaConfig>;
using Uart = Kvasir::UART::
  UartBehavior<HW::UartConfig, Clock, Dma, Dma::Channel::ch0, Dma::Priority::low, 64>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Uart>;

namespace {
using State = Uart::OperationState;

constexpr auto          copyChannel = Dma::Channel::ch1;
constexpr std::uint32_t sioBase     = 0xD000'0000U;
// the first address behind the SRAM (RP2040 datasheet 2.6.2: 264 kB, RP2350 4.2: 520 kB, both from 0x20000000)
#ifdef KVASIR_CHIP_RP2040
constexpr std::uint32_t sramEnd = 0x2004'2000U;
#else
constexpr std::uint32_t sramEnd = 0x2008'2000U;
#endif
constexpr std::size_t frameSize = 16;
constexpr std::size_t inSram    = 12;   // of the frame that runs over the SRAM's end
constexpr auto        timeout   = Uart::txTimeout(frameSize);
constexpr auto        slack     = 2ms;   // the tick in progress and the loop's poll

constexpr Kvasir::DMA::ChannelConfig copy{.priority       = Dma::Priority::low,
                                          .trigger        = Dma::TriggerSource::permanent,
                                          .size           = Dma::TransferSize::size32,
                                          .incrementRead  = true,
                                          .incrementWrite = true};

std::array<std::uint32_t, 16>    source{};
std::array<std::uint32_t, 16>    destination{};
std::array<std::byte, frameSize> frame{};
std::atomic<bool>                called{false};

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    ++(good ? ok : fail);
    UC_LOG_I("DMAERR|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

std::string_view nameOf(State s) {
    switch(s) {
    case State::succeeded: return "succeeded";
    case State::failed:    return "failed";
    case State::ongoing:   return "ongoing";
    }
    return "?";
}

/// One copy of `source.size()` words from `from`; whether its callback came within 10 ms.
bool copyFrom(Kvasir::BusAddress from) {
    destination.fill(0);
    called.store(false, std::memory_order_relaxed);
    Dma::start<copyChannel, copy>(Kvasir::busAddress(destination.data()),
                                  from,
                                  destination.size(),
                                  [] { called.store(true, std::memory_order_release); });
    auto const end = Clock::now() + 10ms;
    while(!called.load(std::memory_order_acquire) && Clock::now() < end) {}
    return called.load(std::memory_order_acquire);
}

void plainCopy() {
    auto const before   = Dma::busErrors();
    bool const callback = copyFrom(sioBase);
    bool const error    = Dma::busError<copyChannel>();
    bool const ready    = Dma::ready<copyChannel>();
    UC_LOG_I("DMAERR|copy from {:#x}: callback {}, bus error {}, ready {}",
             sioBase,
             callback,
             error,
             ready);
    judge(callback && error && !ready, "a copy from the SIO: called back, a bus error, not ready");
    bool const stopped = Dma::abort<copyChannel>();
    judge(stopped && !Dma::busError<copyChannel>() && Dma::ready<copyChannel>()
            && Dma::busErrors() == before + 1,
          "abort() clears it and counts it");
    bool const again = copyFrom(Kvasir::busAddress(source.data()));
    judge(again && !Dma::busError<copyChannel>() && destination == source,
          "the next copy on the channel is right");
}

/// What the receive side has, up to `n` bytes in `wait`; `other` counts what does not equal `expected`.
std::size_t receive(std::span<std::byte const> expected,
                    Clock::duration            wait,
                    std::size_t&               other) {
    auto const               end = Clock::now() + wait;
    std::size_t              n   = 0;
    std::optional<std::byte> b;
    while(Clock::now() < end) {
        if(!Uart::receive(b)) { continue; }
        if(b && n < expected.size() && *b == expected[n]) {
            ++n;
        } else {
            ++other;
        }
    }
    return n;
}

/// Sends `bytes` from `from` and waits until the driver has a result. The bytes that came back are compared with
/// `expected`.
struct Sent {
    State           state;
    Clock::duration took;
    std::size_t     back;
    std::size_t     other;
};

Sent send(std::uint32_t              from,
          std::span<std::byte const> expected) {
    auto const start = Clock::now();
    Uart::sendNocopy(std::span{std::bit_cast<std::byte const*>(from), frameSize});
    Sent s{};
    s.back
      = receive(expected, HW::uartWireTime(frameSize, HW::UartConfig::baudRate) + 1ms, s.other);
    while((s.state = Uart::operationState()) == State::ongoing
          && Clock::now() - start < timeout + 10ms)
    {}
    s.took = Clock::now() - start;
    return s;
}

/// A frame from `from`, of which the DMA can read the first `expected.size()` bytes, then a good one.
void uartFrame(std::string_view           what,
               std::uint32_t              from,
               std::span<std::byte const> expected) {
    auto const errors   = Dma::busErrors();
    auto const timeouts = Uart::txTimeouts();
    auto const bad      = send(from, expected);
    UC_LOG_I("DMAERR|{}: {} after {}, {} bytes back, {} other, bus errors +{}, tx timeouts +{}",
             what,
             nameOf(bad.state),
             std::chrono::duration_cast<std::chrono::microseconds>(bad.took),
             bad.back,
             bad.other,
             Dma::busErrors() - errors,
             Uart::txTimeouts() - timeouts);
    judge(bad.state == State::failed && bad.took <= timeout + slack
            && Dma::busErrors() == errors + 1 && Uart::txTimeouts() == timeouts + 1,
          "failed at its deadline, never succeeded; the bus error and the timeout counted");
    // up to two bytes the channel had read may be lost with it, none is made up
    judge(bad.other == 0 && bad.back <= expected.size(), "nothing sent that was not in the frame");
    auto const good = send(Kvasir::busAddress(frame.data()), frame);
    UC_LOG_I("DMAERR|the frame after it: {}, {} of {} bytes back, {} other",
             nameOf(good.state),
             good.back,
             frameSize,
             good.other);
    judge(good.state == State::succeeded && good.back == frameSize && good.other == 0
            && Dma::busErrors() == errors + 1,
          "the next frame goes out whole");
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I("245_dma_bus_error: the DMA reads where it cannot, the program sees it and goes on");
    for(std::size_t i = 0; i != source.size(); ++i) { source[i] = 0xA500'0000U + i; }
    for(std::size_t i = 0; i != frame.size(); ++i) { frame[i] = std::byte(0x40U + i); }

    plainCopy();

    // the transmitter's output into the receiver, inside the UART
    apply(set(Uart::Regs::UARTCR::lbe));
    Clock::delay(2ms);
    for(std::optional<std::byte> b; Uart::receive(b);) {}

    uartFrame("a frame from the SIO", sioBase, {});

    // the last bytes of the SRAM are whatever lies there: compared with themselves
    std::array<std::byte, inSram> tail{};
    std::copy_n(std::bit_cast<std::byte const*>(sramEnd - inSram), inSram, tail.begin());
    uartFrame("a frame over the end of the SRAM", sramEnd - inSram, tail);

    UC_LOG_I("DMAERR|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
