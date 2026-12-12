// 106_uart_dma_stream: the board's UART streamed by DMA both ways (chip/rp_common/UARTStream.hpp) and looped back to
// itself (jumper TX to RX, as 33). Judges itself: UARTSTREAM|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Atomic::BipBuffer behind TX: write() copies, writeReserve()/writeCommit() fill the buffer in place; every
//     contiguous run is one DMA sequence, started from the DMA interrupt when the last one ends
//   - RX as a DMA ring read in place: readReserve() is a span of the ring itself, the cursor from TRANS_COUNT
//   - the receive-timeout interrupt with the DMA draining the FIFO: counted for one round with UARTIMSC.RTIM set
//   - how long interrupts may be masked before the ring stalls (maskBudgetChars), and a masked stretch inside it
//     that loses nothing
//   - a reader that falls a ring behind: the ring stalls, the FIFO takes 32 more characters, the rest is counted as
//     overruns (no RTS/CTS here) - everything that arrives is intact, nothing is lost silently
//   - receive(): the queue UART's interface on top, a break as one empty optional
//   - the UART's own pins and an RTS/CTS config (UART0: CTS GPIO2, RTS GPIO3) compiled but not run: those pins are the
//     board's I2C header (set RtsCtsJumper and jumper GPIO3 to GPIO2 to run it)
#include "AssertMessage.hpp"
#include "Board.hpp"
#include "Units.hpp"

#include <algorithm>
#include <array>
#include <chip/rp_common/UARTStream.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <optional>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock
  = HW::TimerClock;   // runs with interrupts masked (the masked round), unlike the SysTick clock

namespace HW {
struct UartConfig {
    static constexpr auto clockSpeed    = clockSpeedValue;
    static constexpr auto instance      = Board::uartInstance;
    static constexpr auto txPinLocation = Pin::uart_tx{};
    static constexpr auto rxPinLocation = Pin::uart_rx{};
    static constexpr auto baudRate      = 1'000'000;
    static constexpr auto dataBits      = Kvasir::Hal::Uart::DataBits::bits8;
    static constexpr auto parity        = Kvasir::Hal::Uart::Parity::none;
    static constexpr auto stopBits      = Kvasir::Hal::Uart::StopBits::stop1;
    static constexpr auto isrPriority   = 3;
};
}   // namespace HW

struct DmaConfig {
    static constexpr auto channels
      = Kvasir::DMA::Channels<Kvasir::DMA::DMAChannel::ch2, Kvasir::DMA::DMAChannel::ch3>{};
    static constexpr auto callbackFunctionSize = 4;   // the stream's callbacks are plain functions
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

constexpr std::size_t txBytes   = 1024;
constexpr std::size_t ringBytes = 2048;
constexpr std::size_t segments  = 4;

using Uart = Kvasir::UART::UartStream<HW::UartConfig,
                                      Clock,
                                      Dma,
                                      Kvasir::UART::TxStream<Dma::Channel::ch2, txBytes>,
                                      Kvasir::UART::RxRing<Dma::Channel::ch3, ringBytes, segments>>;

// Flow control: the same stream with RTS and CTS. UART0's CTS/RTS are GPIO2/3, the board's I2C header, so it is only
// compiled here (its pin and periphery steps must build); RtsCtsJumper = true runs the example with it.
constexpr bool rtsCtsJumper = false;

struct FlowConfig : HW::UartConfig {
    static constexpr auto ctsPinLocation = HW::Gpio<2>{};
    static constexpr auto rtsPinLocation = HW::Gpio<3>{};
};

using UartFlow
  = Kvasir::UART::UartStream<FlowConfig,
                             Clock,
                             Dma,
                             Kvasir::UART::TxStream<Dma::Channel::ch2, txBytes>,
                             Kvasir::UART::RxRing<Dma::Channel::ch3, ringBytes, segments>>;
static_assert(sizeof(UartFlow::initStepPinConfig) != 0
              && sizeof(UartFlow::initStepPeripheryConfig) != 0);

using Port = std::conditional_t<rtsCtsJumper, UartFlow, Uart>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         HW::SystickClock,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Port>;

namespace {
constexpr std::uint32_t baud      = HW::UartConfig::baudRate;
constexpr std::uint32_t bigRound  = 64 * 1024;
constexpr std::uint32_t stallSend = 8 * 1024;
constexpr std::uint32_t fifoChars = 32;   // the PL011's receive FIFO (RP2040 4.2.2, RP2350 12.1.2)

constexpr auto maskBudget = HW::uartWireTime(Port::maskBudgetChars, baud);
constexpr auto maskFor    = maskBudget / 2;
constexpr auto readerGap
  = HW::uartWireTime(stallSend, baud) + 5ms;   // the reader sleeps through the whole send
static_assert(Port::maskBudgetChars == ringBytes / segments * (segments - 1));
static_assert(maskFor > 5ms,
              HW::msg("the masked stretch is ",
                      maskFor.count(),
                      " us; the round needs a few ms to mean anything"));

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("UARTSTREAM|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// the byte at position i of a round's stream: no short period, differs between rounds
constexpr std::byte pattern(std::uint32_t round,
                            std::uint32_t i) {
    return static_cast<std::byte>((i * 7U + (i >> 8U) + round * 13U) & 0xFFU);
}

struct Result {
    std::uint32_t sent{};
    std::uint32_t got{};
    std::uint32_t bad{};
};

// Send `total` bytes of round `round`'s pattern and read them back in place. Even chunks are formatted into a
// reservation, odd ones copied in with write(). `maskAfter` != 0: once that many bytes are back, interrupts are
// masked for MaskFor.
Result loopback(std::uint32_t round,
                std::uint32_t total,
                std::uint32_t maskAfter = 0) {
    Result                     r{};
    auto const                 deadline = Clock::now() + HW::uartWireTime(total, baud) * 2 + 100ms;
    bool                       masked   = maskAfter == 0;
    std::uint32_t              chunk    = 0;
    std::array<std::byte, 200> copyBuf{};
    while(r.got < total && Clock::now() < deadline) {
        if(r.sent < total) {
            if((chunk & 1U) == 0) {
                auto const want = std::min<std::uint32_t>(256, total - r.sent);
                if(auto s = Port::writeReserve(want); !s.empty()) {
                    for(auto& b : s) { b = pattern(round, r.sent++); }
                    Port::writeCommit(s.size());
                    ++chunk;
                }
            } else {
                auto const want = std::min<std::uint32_t>(copyBuf.size(), total - r.sent);
                for(std::uint32_t i = 0; i != want; ++i) {
                    copyBuf[i] = pattern(round, r.sent + i);
                }
                auto const taken = Port::write(std::span{copyBuf}.first(want));
                r.sent += static_cast<std::uint32_t>(taken);
                if(taken != 0) { ++chunk; }
            }
        }
        for(auto s = Port::readReserve(); !s.empty(); s = Port::readReserve()) {
            for(auto b : s) { r.bad += b != pattern(round, r.got++) ? 1U : 0U; }
            Port::readCommit(s.size());
        }
        if(!masked && r.got >= maskAfter) {
            masked = true;
            Kvasir::Core::IrqGuard guard{};
            auto const             until = Clock::now() + maskFor;
            while(Clock::now() < until) {}
        }
    }
    return r;
}

void drain() {
    auto const until = Clock::now() + 20ms;
    while(Clock::now() < until) {
        for(auto s = Port::readReserve(); !s.empty(); s = Port::readReserve()) {
            Port::readCommit(s.size());
        }
    }
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "106_uart_dma_stream: UART{} {} baud, TX bip {} B on ch2, RX ring {} B ({} x {}) on ch3",
      HW::UartConfig::instance,
      baud,
      txBytes,
      ringBytes,
      segments,
      ringBytes / segments);
    UC_LOG_I("ring covers {} of masked interrupts ({} chars) before it stalls",
             maskBudget,
             Port::maskBudgetChars);

    // 1: 64 KiB, the receive-timeout interrupt unmasked for this round only
    apply(set(Port::Regs::UARTIMSC::rtim));
    auto const t0  = Clock::now();
    auto const big = loopback(1, bigRound);
    auto const dt  = Clock::now() - t0;
    apply(clear(Port::Regs::UARTIMSC::rtim));
    auto const timeouts = Port::receiveTimeouts();
    auto       lost     = Port::rxLost();
    UC_LOG_I("receive-timeout interrupts with the DMA draining: {} in {} B", timeouts, big.got);
    UC_LOG_I("round 1: {} B out, {} B back in place in {}, {} bad, {} overruns, {} stalls",
             big.sent,
             big.got,
             std::chrono::duration_cast<std::chrono::milliseconds>(dt),
             big.bad,
             lost.overruns,
             lost.stalls);
    if(big.got == 0) { UC_LOG_W("nothing received - is TX jumpered to RX?"); }
    judge(big.sent == bigRound && big.got == bigRound && big.bad == 0, "64 KiB looped back intact");
    judge(lost.overruns == 0 && lost.stalls == 0 && lost.framing == 0,
          "no loss, no stall in round 1");
    judge(Port::txIdle(), "TX idle after the round");

    // 2: interrupts masked for half the budget in the middle of an 8 KiB round
    auto const before = Port::rxLost();
    auto const masked = loopback(2, stallSend, 1024);
    lost              = Port::rxLost();
    UC_LOG_I("masked round: interrupts off {} after 1 KiB, {} of {} B back, {} bad, {} stalls",
             maskFor,
             masked.got,
             stallSend,
             masked.bad,
             lost.stalls - before.stalls);
    judge(masked.got == stallSend && masked.bad == 0 && lost.stalls == before.stalls
            && lost.overruns == before.overruns,
          "masked within the budget: nothing stalled, nothing lost");

    // 3: the reader sleeps while 8 KiB arrive: the ring fills and stalls, the FIFO takes 32 more, the rest overruns
    {
        std::uint32_t sent = 0;
        auto const    stop = Clock::now() + readerGap;
        while(Clock::now() < stop) {
            if(sent < stallSend) {
                if(auto s = Port::writeReserve(std::min<std::uint32_t>(256, stallSend - sent));
                   !s.empty())
                {
                    for(auto& b : s) { b = pattern(3, sent++); }
                    Port::writeCommit(s.size());
                }
            }
        }
        std::uint32_t got = 0;
        std::uint32_t bad = 0;
        auto const    end = Clock::now() + 10ms;
        while(Clock::now() < end) {
            for(auto s = Port::readReserve(); !s.empty(); s = Port::readReserve()) {
                for(auto b : s) { bad += b != pattern(3, got++) ? 1U : 0U; }
                Port::readCommit(s.size());
            }
        }
        auto const after = Port::rxLost();
        UC_LOG_I(
          "stall round: reader paused {} -> {} B back ({} ring + {} FIFO), {} bad, {} stall(s), {} "
          "overrun(s)",
          std::chrono::duration_cast<std::chrono::milliseconds>(readerGap),
          got,
          ringBytes,
          got - std::min<std::uint32_t>(got, ringBytes),
          bad,
          after.stalls - lost.stalls,
          after.overruns - lost.overruns);
        judge(bad == 0 && got >= ringBytes && got <= ringBytes + fifoChars + 1,
              "what arrived is the stream's start, intact");
        judge(after.stalls > lost.stalls && after.overruns > lost.overruns,
              "the stall and the overruns are counted");
        lost = after;
    }
    drain();
    auto const recovered = loopback(4, 4096);
    UC_LOG_I("after the stall: {} of 4096 B back, {} bad", recovered.got, recovered.bad);
    judge(recovered.got == 4096 && recovered.bad == 0, "the ring runs on after a stall");

    // 4: receive(), and a break in the stream as one empty optional
    {
        std::array<std::byte, 512> block{};
        for(std::uint32_t i = 0; i != block.size(); ++i) { block[i] = pattern(5, i); }
        // receive() reports errors counted since its last call - here the stall round's overruns: take that first
        std::optional<std::byte> b{};
        std::uint32_t            stale = 0;
        while(Port::receive(b)) { ++stale; }
        judge(stale == 1 && !b, "receive(): the stall round's overruns as one empty optional");
        (void)Port::write(block);
        std::uint32_t got   = 0;
        std::uint32_t bad   = 0;
        auto const    until = Clock::now() + 50ms;
        while(got < block.size() && Clock::now() < until) {
            while(Port::receive(b)) {
                bad += !b || *b != block[got] ? 1U : 0U;
                ++got;
            }
        }
        while(!Port::txIdle()) {}
        apply(set(Port::Regs::UARTLCR_H::brk));
        auto const brk = Clock::now() + HW::uartWireTime(3, baud);
        while(Clock::now() < brk) {}
        apply(clear(Port::Regs::UARTLCR_H::brk));
        std::uint32_t markers = 0;
        std::uint32_t bytes   = 0;
        auto const    settle  = Clock::now() + 2ms;
        while(Clock::now() < settle) {
            while(Port::receive(b)) {
                if(b) {
                    ++bytes;
                } else {
                    ++markers;
                }
            }
        }
        UC_LOG_I(
          "receive(): {} of {} B, {} bad; break: {} marker(s), {} byte(s), {} break(s) counted",
          got,
          block.size(),
          bad,
          markers,
          bytes,
          Port::rxLost().breaks - lost.breaks);
        judge(got == block.size() && bad == 0, "receive() reads the ring byte by byte");
        // the break character itself (0 with BE set) reaches the ring as a 0 byte: std::byte elements drop the flag,
        // the BE interrupt makes the marker
        judge(markers == 1 && bytes == 1 && Port::rxLost().breaks == lost.breaks + 1,
              "a break: one empty optional (and its 0 character)");
    }

    UC_LOG_I("UARTSTREAM|DONE|ok={}|fail={}", ok, fail);

    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
