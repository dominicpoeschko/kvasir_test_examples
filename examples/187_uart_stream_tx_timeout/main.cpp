// 187_uart_stream_tx_timeout: a UartStream's transmit side tells a peer that holds the line (CTS deasserted) from a DMA
// completion that never comes, and its receive side comes back after its channel died. A stall the peer asks for is
// waited out however long it lasts; with CTS asserted, or without CTS (the 187_uart_stream_tx_timeout_nocts image of
// the same source), no progress for twice a character frame plus 1 ms ends the run in flight: sent if the channel did
// move every byte, else given up and counted, the DMA and the UART set up again if they were reset or switched off, the
// next run goes out. Judges itself: STREAMTO|CHECK|..., then STREAMTO|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::UART::UartStream<Config, Clock, Dma, Tx, Rx> (chip/rp_common/UARTStream.hpp): the clock is a required
//     argument and times the transmit side's watch, which runs in the producer's calls (write, writeReserve,
//     writeCommit, txFree, txIdle, txFailed); Uart::txStallTimeout is the bound
//   - CTS (this image; ctsPinLocation GPIO2, UART0's CTS on both chips): the peer's CTS is forced through IO_BANK0
//     GPIO2_CTRL.INOVER (low = asserted, high = deasserted: RP2040 datasheet Table 285, RP2350 9.11.1) - no wiring.
//     Held deasserted for 50 ms in the middle of a run: no timeout. Toggled every 3 ms and every 0.3 ms (faster than the
//     bound) through healthy runs: no timeout either. But a dead channel under a peer that toggles CTS every 0.3 ms is
//     found once the UART's TX FIFO ran dry, and a UART reset or disabled while the peer holds CTS at the bound: CTS
//     counts only while the UART could send and holds characters
//   - long interrupts (2 ms, longer than the bound, from a DMA channel paced by the DMA timer) while main polls the stream
//     in a tight loop: no give-up - a look the interrupt splits reads its clock with the interrupts held off
//   - a completion interrupt that is no completion (common/ForcedCompletion.hpp: INTF0 forced for ~10 us in the middle
//     of a run): the run goes on, its bytes stay held, every byte goes out once, the next write queues behind it
//   - a lost interrupt enable (INTE0's bit cleared): the run's bytes all go, its completion never comes; the watch ends
//     it as sent at the bound, writes INTE0 again and counts it (txTimeouts, not txFailed)
//   - the completion and the give-up at the same moment (a race sweep): exactly one ends each run
//   - lost completions in the middle of a 256-byte run (as 180 does for the queue UART): the channel aborted behind the
//     driver's back, the UART block reset, UARTCR.TXE or UARTDMACR.TXDMAE cleared (left enabled: set up again at the
//     give-up, else every later run would time out), the DMA block held in reset. Each is given up at the bound after
//     the last progress the watch saw (the DMA held in reset at its first look: nothing of it moves), txTimeouts()
//     counts it, txFailed() says so until the next write, and the next run goes out by its completion - on the Feather
//     back over the GPIO0 -> GPIO1 jumper byte for byte
//   - the receive side after a DMA reset: the reader's next look finds the ring's channel reset and starts it again
//     with the ring emptied (rxLost().restarts); a run the reader held across it is void (readCommit() false, its
//     elements in rxLost().dropped); the ring's channel aborted in the middle of a segment (its count cleared: no
//     segment's end) shows the reader nothing stale and is started again by its look; the UART's receive DMA switched
//     off is set up again by the reader's look too
//   - one side's repair counted by the other: a give-up that set up a UART whose receive side was down (reset,
//     disabled) adds a restart at the reader's next look, a fault of the transmit side alone adds none; a UART reset the
//     reader's look repairs under a run lets the run end by its completion, but not sent (txFailed, counted)
//   - the reader's look writes INTE0 again only for its own channel or a DMA reset: another channel's cleared bit (as
//     an abort holds it, RP2040-E13) stays cleared
#include "Board.hpp"
#include "ForcedCompletion.hpp"
#include "Units.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chip/rp_common/UARTStream.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>

#ifndef EXAMPLE187_NO_CTS
    #define EXAMPLE187_NO_CTS 0
#endif

using namespace std::chrono_literals;

using Clock = HW::TimerClock;

namespace HW {
struct UartConfig {
    static constexpr auto clockSpeed    = clockSpeedValue;
    static constexpr auto instance      = Board::uartInstance;
    static constexpr auto txPinLocation = Pin::uart_tx{};
    static constexpr auto rxPinLocation = Pin::uart_rx{};
#if !EXAMPLE187_NO_CTS
    // UART0's CTS (RP2040 datasheet 1.4.3 Table 2, RP2350 9.4 Table 677: GPIO2 F2); an input, never driven - on the
    // Feather it is the I2C header's SDA
    static constexpr auto ctsPinLocation = Gpio<2>{};
#endif
    static constexpr auto baudRate    = 115'200;
    static constexpr auto dataBits    = Kvasir::Hal::Uart::DataBits::bits8;
    static constexpr auto parity      = Kvasir::Hal::Uart::Parity::none;
    static constexpr auto stopBits    = Kvasir::Hal::Uart::StopBits::stop1;
    static constexpr auto isrPriority = 3;
};
}   // namespace HW

struct DmaConfig {
    // ch2: the long interrupts (Busy below), then the forced completion's pulse channel
    static constexpr auto channels = Kvasir::DMA::Channels<Kvasir::DMA::DMAChannel::ch0,
                                                           Kvasir::DMA::DMAChannel::ch1,
                                                           Kvasir::DMA::DMAChannel::ch2>{};
    static constexpr auto callbackFunctionSize = 4;   // the stream's callbacks are plain functions
    static constexpr auto isrPriority          = 3;
};

using Dma  = Kvasir::DMA::DmaBase<DmaConfig>;
using Uart = Kvasir::UART::UartStream<
  HW::UartConfig,
  Clock,
  Dma,
  Kvasir::UART::TxStream<Dma::Channel::ch0, 512>,
  // 512, not 1024: the ring is aligned to its size, and on the RP2040 (256 KiB,
  // a 1 KiB margin in the stack's size, common.ld) a 1 KiB alignment did not fit
  // after 12 more bytes of .bss
  Kvasir::UART::RxRing<Dma::Channel::ch1, 512, 4>>;
using Pulse = HW::ForcedCompletion<Dma, Dma::Channel::ch2>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         HW::SystickClock,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Uart>;

// The Pico on the bench has no TX -> RX jumper; the Feather has one (kvasir-chip-rp notes, 180's README).
#ifdef KVASIR_CHIP_RP2040
inline constexpr bool loopbackWired = false;
#else
inline constexpr bool loopbackWired = true;
#endif

namespace {
constexpr bool          withCts   = !EXAMPLE187_NO_CTS;
constexpr auto          txCh      = Dma::Channel::ch0;
constexpr std::uint32_t countMask = 0x0FFF'FFFFU;   // RP2350 TRANS_COUNT: MODE in 31:28
constexpr std::size_t   txBytes   = 512;
constexpr std::size_t   runSize   = 256;   // 22 ms on the wire
constexpr std::size_t   nextSize  = 64;
constexpr auto          baud      = HW::UartConfig::baudRate;
constexpr auto          stall     = Uart::txStallTimeout;
constexpr auto          cutAfter  = 2ms;   // a fault comes this far into a run
constexpr auto          slack     = 2ms;   // the TIMER's tick and the poll loop on top of the bound
static_assert(stall == 1'173us,
              "8N1 at 115200 baud: twice 86.8 us, plus 1 ms");
static_assert(cutAfter < HW::uartWireTime(runSize,
                                          baud),
              "the fault comes in the run");

std::uint32_t ok       = 0;
std::uint32_t fail     = 0;
std::uint32_t runNo    = 0;   // every run's pattern differs from the one before
std::uint32_t timeouts = 0;   // what txTimeouts() should say by now

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("STREAMTO|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

constexpr std::byte pattern(std::uint32_t r,
                            std::uint32_t i) {
    return static_cast<std::byte>((i * 7U + r * 29U + 1U) & 0xFFU);
}

std::uint32_t txCount() { return Dma::remaining<txCh>() & countMask; }

// The peer's CTS, forced at the pad's input to the UART (no wiring): asserted = nUARTCTS low.
void cts(bool asserted) {
    if constexpr(withCts) {
        using Ctrl = Kvasir::Peripheral::IO_BANK0::Registers<>::GPIO<2>::CTRL;
        if(asserted) {
            apply(write(Ctrl::INOVERValC::low));
        } else {
            apply(write(Ctrl::INOVERValC::high));
        }
    } else {
        static_cast<void>(asserted);
    }
}

// Whatever the receive ring holds now (a fault leaves a cut run behind). Each empty look is also the receive side's
// watch: a ring whose channel died is started again here.
void drain() {
    Clock::delay(HW::uartWireTime(40, baud));   // the FIFO's last characters
    for(auto s = Uart::readReserve(); !s.empty(); s = Uart::readReserve()) {
        static_cast<void>(Uart::readCommit(s.size()));
    }
}

// `n` bytes of run `r`'s pattern from position `from` on
void send(std::uint32_t r,
          std::size_t   n,
          std::uint32_t from = 0) {
    std::array<std::byte, runSize> buf{};
    for(std::uint32_t i = 0; i != n; ++i) { buf[i] = pattern(r, from + i); }
    auto const taken = Uart::write(std::span{buf}.first(n));
    if(taken != n) { UC_LOG_W("STREAMTO|write took {} of {} bytes", taken, n); }
}

// How many of `n` bytes of run `r` came back over the jumper within `timeout`, and how many were wrong.
struct Back {
    std::uint32_t got{};
    std::uint32_t bad{};
};

[[maybe_unused]] Back receive(std::uint32_t   r,
                              std::size_t     n,
                              Clock::duration timeout) {
    Back       b{};
    auto const end = Clock::now() + timeout;
    while(b.got < n && Clock::now() < end) {
        for(auto s = Uart::readReserve(); !s.empty(); s = Uart::readReserve()) {
            for(auto c : s) {
                if(b.got < n) { b.bad += c != pattern(r, b.got) ? 1U : 0U; }
                ++b.got;
            }
            static_cast<void>(Uart::readCommit(s.size()));
        }
    }
    return b;
}

// What the jumper has brought back of run `r` so far, added to `b` (no wait).
[[maybe_unused]] void takeBack(Back&         b,
                               std::uint32_t r) {
    for(auto s = Uart::readReserve(); !s.empty(); s = Uart::readReserve()) {
        for(auto c : s) {
            b.bad += c != pattern(r, b.got) ? 1U : 0U;
            ++b.got;
        }
        static_cast<void>(Uart::readCommit(s.size()));
    }
}

/// Polls the stream (each call is a look of the watch) until the run is idle or `bound` passed; how long it took.
Clock::duration untilIdle(Clock::time_point start,
                          Clock::duration   bound) {
    while(!Uart::txIdle() && Clock::now() - start < bound) {}
    return Clock::now() - start;
}

std::int64_t us(Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::microseconds>(d).count();
}

/// A run that goes out whole: idle after its wire time, no timeout, txFailed() clear, and over the jumper intact.
void runGoesOut(std::size_t      n,
                std::string_view what) {
    drain();
    auto const r      = ++runNo;
    auto const before = Uart::txTimeouts();
    auto const start  = Clock::now();
    send(r, n);
    auto const took = untilIdle(start, HW::uartWireTime(n, baud) + 20ms);
    bool       good = Uart::txIdle() && Uart::txTimeouts() == before && !Uart::txFailed();
    if constexpr(loopbackWired) {
        auto const b = receive(r, n, 10ms);
        UC_LOG_I("STREAMTO|{}: {} of {} bytes back, {} wrong", what, b.got, n, b.bad);
        good = good && b.got == n && b.bad == 0;
    }
    UC_LOG_I("STREAMTO|{}: idle after {} us ({} us on the wire), tx timeouts {}",
             what,
             us(took),
             HW::uartWireTime(n, baud).count(),
             Uart::txTimeouts());
    judge(good,
          loopbackWired ? "the run goes out by its completions and comes back over the jumper"
                        : "the run goes out by its completions (no jumper on this board)");
}

/// `total` bytes written in 64-byte chunks as room frees up and read back as they arrive, CTS toggled every `period`:
/// no timeout, every byte goes out.
[[maybe_unused]] void ctsToggled(std::uint32_t    total,
                                 Clock::duration  period,
                                 std::string_view what) {
    drain();
    constexpr std::uint32_t chunk   = 64;
    auto const              r       = ++runNo;
    auto const              t0      = Clock::now();
    bool                    on      = true;
    std::uint32_t           toggles = 0;
    std::uint32_t           sent    = 0;
    Back                    tb{};
    auto                    next = Clock::now() + period;
    while((sent < total || !Uart::txIdle()) && Clock::now() - t0 < 500ms) {
        if(sent < total && Uart::txFree() >= chunk) {
            std::array<std::byte, chunk> buf{};
            auto const                   n = std::min<std::uint32_t>(chunk, total - sent);
            for(std::uint32_t i = 0; i != n; ++i) { buf[i] = pattern(r, sent + i); }
            sent += static_cast<std::uint32_t>(Uart::write(std::span{buf}.first(n)));
        }
        if constexpr(loopbackWired) { takeBack(tb, r); }
        if(Clock::now() >= next) {
            on = !on;
            cts(on);
            ++toggles;
            next = Clock::now() + period;
        }
    }
    cts(true);
    auto const took = Clock::now() - t0;
    if constexpr(loopbackWired) {
        auto const end
          = Clock::now() + 5ms;   // the last characters the FIFO and the wire still held
        while(tb.got < total && Clock::now() < end) { takeBack(tb, r); }
    } else {
        tb = Back{total, 0};
    }
    UC_LOG_I(
      "STREAMTO|{}: toggled {} times, {} bytes out in {} us, tx timeouts {}, {} back, {} wrong",
      what,
      toggles,
      sent,
      us(took),
      Uart::txTimeouts(),
      tb.got,
      tb.bad);
    judge(toggles >= 4 && sent == total && Uart::txIdle() && Uart::txTimeouts() == timeouts
            && tb.got == total && tb.bad == 0,
          "a peer that toggles CTS: no timeout, every byte goes out");
}

// Long interrupts while main polls the stream: a DMA channel paced by the DMA's timer 0 (clk_sys / 65535, a transfer
// every 437 us at 150 MHz, 524 us at 125 MHz) ends every Paced transfers in the DMA interrupt, which then busy-waits
// BusyFor - longer than the stall bound - and starts the channel again. A look of the watch that such an interrupt splits
// must not date what it then sees to before the interrupt, or the next look (microseconds later, nothing moved yet)
// would find "no progress for longer than the bound" and give a healthy run up.
namespace Busy {
    constexpr auto                       ch      = Dma::Channel::ch2;
    constexpr auto                       busyFor = 2ms;
    constexpr std::uint32_t              paced   = 8;
    constexpr Kvasir::DMA::ChannelConfig cfg{.trigger        = Dma::TriggerSource::timer0,
                                             .size           = Dma::TransferSize::size32,
                                             .incrementRead  = false,
                                             .incrementWrite = false};
    static_assert(busyFor > stall,
                  "each interrupt lasts longer than the bound");

    std::uint32_t word{};   // the channel copies it onto itself
    std::uint32_t volatile hits{};
    bool volatile on{};

    std::uint32_t address() { return std::bit_cast<std::uint32_t>(&word); }

    void onDone() {
        if(!on) { return; }
        hits = hits + 1U;
        Clock::delay(busyFor);
        Dma::retrigger<ch, cfg>(address(), address(), paced);
    }

    void start() {
        using D = Dma::Regs;
        apply(write(D::TIMER0::x, Kvasir::Register::value<std::uint32_t{1}>()),
              write(D::TIMER0::y, Kvasir::Register::value<std::uint32_t{0xFFFF}>()));
        hits = 0;
        on   = true;
        Dma::start<ch, cfg>(address(), address(), paced, &onDone);
    }

    void stop() {
        on = false;   // main runs only between the interrupts: none is in onDone now
        static_cast<void>(Dma::abort<ch>());
    }
}   // namespace Busy

/// Four whole runs, each polled by txFree() in a tight loop while the long interrupts come: no give-up, every byte out.
void longInterrupts() {
    constexpr std::uint32_t rounds = 4;
    drain();
    auto const t0 = Clock::now();
    Busy::start();
    Back b{};
    for(std::uint32_t i = 0; i != rounds; ++i) {
        auto const r = ++runNo;
        send(r, runSize);
        auto const end = Clock::now() + 2 * HW::uartWireTime(runSize, baud) + 20ms;
        while(Uart::txFree() != txBytes && Clock::now() < end) {}
        while(!Uart::txIdle() && Clock::now() < end) {}
        if constexpr(loopbackWired) {
            auto const got = receive(r, runSize, 10ms);
            b.got += got.got;
            b.bad += got.bad;
        } else {
            b.got += runSize;
        }
    }
    Busy::stop();
    auto const hits = Busy::hits;
    UC_LOG_I(
      "STREAMTO|long interrupts: {} of {} us while polling, {} bytes out in {} us, tx timeouts {}, "
      "txFailed {}, {} "
      "back, {} wrong",
      hits,
      std::chrono::duration_cast<std::chrono::microseconds>(Busy::busyFor).count(),
      rounds * runSize,
      us(Clock::now() - t0),
      Uart::txTimeouts(),
      Uart::txFailed(),
      b.got,
      b.bad);
    judge(hits >= 2 * rounds && Uart::txTimeouts() == timeouts && !Uart::txFailed()
            && Uart::txIdle() && b.got == rounds * runSize && b.bad == 0,
          "long interrupts between the looks: no give-up, every byte goes out");
}

/// A completion interrupt that is no completion, in the middle of a run: the run in flight is not done, so the callback
/// leaves it - its bytes stay held (txFree() unchanged across it), the next write queues behind it instead of being
/// started on the live channel, and both go out once and in order.
void forcedCompletion() {
    drain();
    auto const r = ++runNo;
    send(r, runSize);
    Clock::delay(cutAfter);
    auto const freeBefore = Uart::txFree();
    bool const fired      = Pulse::fire<txCh, Clock>();
    auto const freeAfter  = Uart::txFree();
    send(r, nextSize, runSize);   // the pattern goes on
    auto const t0   = Clock::now();
    auto const took = untilIdle(t0, HW::uartWireTime(runSize + nextSize, baud) + 20ms);
    Back       b{runSize + nextSize, 0};
    if constexpr(loopbackWired) { b = receive(r, runSize + nextSize, 10ms); }
    UC_LOG_I(
      "STREAMTO|a forced completion {} us into a run: fired {}, free {} before, {} after; idle "
      "after {} us, tx timeouts "
      "{}, txFailed {}, {} of {} back, {} wrong",
      us(cutAfter),
      fired,
      freeBefore,
      freeAfter,
      us(took),
      Uart::txTimeouts(),
      Uart::txFailed(),
      b.got,
      runSize + nextSize,
      b.bad);
    judge(fired && freeAfter == freeBefore && Uart::txIdle() && Uart::txTimeouts() == timeouts
            && !Uart::txFailed() && b.got == runSize + nextSize && b.bad == 0,
          "a forced completion ends nothing: the run goes on, the next write queues behind it, "
          "every byte once");
}

/// INTE0 loses the TX channel's bit in the middle of a run: the channel moves every byte, its completion never comes.
/// The watch finds the run done in the hardware and ends it as sent at the bound, writes INTE0 again
/// (DmaBase::setUpAgainIfReset) and counts the repair - a timeout, but no txFailed.
void lostInterruptEnable() {
    drain();
    auto const r = ++runNo;
    send(r, runSize);
    Clock::delay(cutAfter);
    using D          = Dma::Regs;
    auto const inte  = get<0>(apply(read(D::INTE0::inte0)));
    auto const txBit = 1U << static_cast<unsigned>(txCh);
    auto const t0    = Clock::now();
    apply(write(D::INTE0::inte0, inte & ~txBit));
    auto const budget = HW::uartWireTime(runSize, baud) + stall + slack;
    while(Uart::txFree() != txBytes && Clock::now() - t0 < budget + 20ms) {}
    auto const took   = Clock::now() - t0;
    bool const back   = (get<0>(apply(read(D::INTE0::inte0))) & txBit) != 0;
    auto const failed = Uart::txFailed();
    untilIdle(t0, budget + 20ms);
    Back b{runSize, 0};
    if constexpr(loopbackWired) { b = receive(r, runSize, 10ms); }
    ++timeouts;
    UC_LOG_I(
      "STREAMTO|interrupt enable lost {} us into a run: ended after {} us, INTE0 written again {}, "
      "tx timeouts {}, "
      "txFailed {}, {} back, {} wrong",
      us(cutAfter),
      us(took),
      back,
      Uart::txTimeouts(),
      failed,
      b.got,
      b.bad);
    judge(
      took < budget && back && Uart::txTimeouts() == timeouts && !failed && b.got == runSize
        && b.bad == 0,
      "a lost completion interrupt: the run ended as sent at the bound, INTE0 repaired, counted");
    runGoesOut(nextSize, "the next run");
}

// The completion and the give-up at the same moment, many times. Each try: a 40-byte run, its channel paused (CTRL.EN
// cleared: "Clearing EN while BUSY is high pauses the channel", RP2040 datasheet Table 125 md l.6381, RP2350 Table 1259
// md l.60098) with at most `left` transfers to go, the stream polled all the while (each call a look of the watch), and
// the channel let go (EN set: a running channel ignores the trigger that write is, RP2350 md l.58769, RP2040 md l.5502)
// a sweep of offsets around the bound, right before a look - the last transfers then land before, inside or after the
// look that gives up. Exactly one of the two ends each run: sent (every byte back, no timeout) or given up (txFailed,
// one timeout, the transfers it stopped missing). A run counted failed whose bytes all came back - a completion that
// raced the give-up counted as a loss - or one whose count does not match, fails.
namespace Race {
    constexpr std::size_t n = 40;
    using Ctrl              = Dma::Regs::CH<static_cast<unsigned>(txCh)>::CTRL_TRIG;

    void spin(std::uint32_t k) {
        for(std::uint32_t i = 0; i != k; ++i) { __asm__ volatile("nop"); }
    }

    // let the paused channel go; never touch one the watch aborted (an EN write would trigger an idle channel)
    void release() {
        if(!Dma::ready<txCh>()) { apply(set(Ctrl::en)); }
    }
}   // namespace Race

void raceStress() {
    std::uint32_t tries        = 0;
    std::uint32_t early        = 0;
    std::uint32_t sentAtBound  = 0;
    std::uint32_t givenUp      = 0;
    std::uint32_t inconsistent = 0;
    for(std::uint32_t left : {1U, 4U, 8U, 12U}) {
        for(int offset = -3; offset <= 3; ++offset) {
            for(std::uint32_t k : {0U, 7U, 14U, 21U}) {
                drain();
                auto const r      = ++runNo;
                auto const before = Uart::txTimeouts();
                send(r, Race::n);
                auto const deadline = Clock::now() + 10ms;
                while(txCount() > left && Clock::now() < deadline) {
                    static_cast<void>(Uart::txFree());
                }
                apply(clear(Race::Ctrl::en));
                auto const tPause   = Clock::now();
                auto const letGo    = stall + std::chrono::microseconds{offset};
                bool       released = false;
                while(Uart::txFree() != txBytes && Clock::now() - tPause < stall + 10ms) {
                    if(!released && Clock::now() - tPause >= letGo) {
                        Race::spin(k);
                        Race::release();
                        released = true;
                    }
                }
                if(!released) { Race::release(); }
                auto const ended   = Clock::now() - tPause;
                bool const failed  = Uart::txFailed();
                auto const counted = Uart::txTimeouts() - before;
                untilIdle(Clock::now(), 10ms);
                Back b{static_cast<std::uint32_t>(failed ? 0 : Race::n), 0};
                if constexpr(loopbackWired) { b = receive(r, Race::n, failed ? 5ms : 10ms); }
                ++tries;
                bool const good = failed ? counted == 1 && (!loopbackWired || b.got < Race::n)
                                         : counted == 0 && b.got == Race::n && b.bad == 0;
                if(!good) {
                    ++inconsistent;
                    UC_LOG_W(
                      "STREAMTO|race try {} (left {}, offset {} us, spin {}): failed {}, counted "
                      "{}, {} of {} back, "
                      "{} wrong",
                      tries,
                      left,
                      offset,
                      k,
                      failed,
                      counted,
                      b.got,
                      Race::n,
                      b.bad);
                }
                if(failed) {
                    ++givenUp;
                    ++timeouts;
                } else if(ended >= stall - 5us) {
                    ++sentAtBound;
                } else {
                    ++early;
                }
            }
        }
    }
    UC_LOG_I(
      "STREAMTO|race sweep: {} runs: {} sent early, {} sent at the bound, {} given up; {} "
      "inconsistent; tx timeouts {}",
      tries,
      early,
      sentAtBound,
      givenUp,
      inconsistent,
      Uart::txTimeouts());
    judge(inconsistent == 0 && givenUp > 0 && sentAtBound + early > 0
            && Uart::txTimeouts() == timeouts,
          "completion and give-up at the same moment: exactly one ends each run");
}

/// A run whose completion `fault` takes away CutAfter in: given up at the bound after the last progress the watch saw
/// (its first look after the fault sees the count moved since the look before it), one timeout more, txFailed() until
/// the next write; then the next run. `dmaHeld`: the DMA held in reset - nothing of it can be read or move, so the first
/// look already finds no progress for longer than the bound (the last look was before CutAfter). `ctsHeld`: the peer
/// holds CTS from 1 ms before the fault until the give-up - the FIFO full, every look until then is progress; a UART
/// that cannot send any more is no peer's stall and is found at the bound all the same. `rxDown`: the fault took the
/// receive side down too (a UART reset or disabled) - the give-up that sets the UART up again counts it for the reader,
/// whose next look adds one restart (only the transmit side's watch looks until the give-up).
template<typename Fault>
void loseCompletion(std::string_view how,
                    Fault            fault,
                    bool             dmaHeld = false,
                    bool             ctsHeld = false,
                    bool             rxDown  = false) {
    drain();
    auto const restarts = Uart::rxLost().restarts;
    send(++runNo, runSize);
    Clock::delay(cutAfter);
    if(ctsHeld) {
        cts(false);
        auto const held = Clock::now() + 1ms;
        while(Clock::now() < held) { static_cast<void>(Uart::txFree()); }
    }
    auto const t0 = Clock::now();
    fault();
    ++timeouts;
    // looks of the watch (txFree() is one) until it gives up; then the transmitter empties what it already held
    while(Uart::txTimeouts() != timeouts && Clock::now() - t0 < stall + 20ms) {
        static_cast<void>(Uart::txFree());
    }
    auto const took = Clock::now() - t0;
    // what the write still holds after the run in flight: a write that wrapped the buffer is two runs, and only the
    // one in flight is given up - the transmitter's idle comes after the FIFO's characters and these
    auto const queued = txBytes - Uart::txFree();
    if(ctsHeld) { cts(true); }
    auto const idle = untilIdle(t0, stall + 30ms);
    UC_LOG_I(
      "STREAMTO|{}: given up after {} us (bound {} us), {} bytes queued behind it, idle after {} "
      "us, tx timeouts {}, "
      "txFailed {}",
      how,
      us(took),
      stall.count(),
      queued,
      us(idle),
      Uart::txTimeouts(),
      Uart::txFailed());
    bool const atBound = dmaHeld ? took < 200us : took >= stall - 200us && took <= stall + slack;
    judge(Uart::txIdle() && atBound && Uart::txTimeouts() == timeouts && Uart::txFailed(),
          dmaHeld   ? "given up at the first look (the DMA held in reset), counted, txFailed"
          : ctsHeld ? "given up at the bound although the peer holds CTS, counted, txFailed"
                    : "given up at the bound, counted, txFailed");
    judge(Uart::txFailed() && Uart::txFree() == txBytes && Uart::txFailed(),
          "txFailed stays until the next write, the buffer is free again");
    // the reader's next look (rxLost() is one): the ring's channel went with the DMA - started again; or the give-up set
    // up a UART whose receive side was down - counted as a restart; any other fault cost the receive side nothing
    auto const l      = Uart::rxLost();
    auto const expect = dmaHeld || rxDown ? 1U : 0U;
    UC_LOG_I("STREAMTO|{}: receive side restarted {} time(s), {} element(s) dropped",
             how,
             l.restarts - restarts,
             l.dropped);
    judge(l.restarts == restarts + expect,
          dmaHeld  ? "the receive ring found dead by the reader's look and started again"
          : rxDown ? "the receive side the give-up set up again counted for the reader"
                   : "a fault of the transmit side alone costs the receive side nothing");
    runGoesOut(nextSize, "the next run");
}

/// The other way round: the UART reset under a run (pulsed), and the reader's look (rxLost()) finds it first and sets
/// it up again. The run goes on and ends by its completion, but the reset threw away what the TX FIFO and the shift
/// register held: the run is not sent - txFailed(), one timeout more - though its channel moved every byte; the
/// receive side counts its own restart.
void resetRepairedByReader() {
    drain();
    auto const l0 = Uart::rxLost();
    auto const r  = ++runNo;
    send(r, runSize);
    Clock::delay(cutAfter);
    auto const t0 = Clock::now();
    apply(set(Kvasir::Rp::Block<Uart::Regs>::reset));
    apply(clear(Kvasir::Rp::Block<Uart::Regs>::reset));
    auto const l1 = Uart::rxLost();   // the reader's look first
    ++timeouts;
    auto const took   = untilIdle(t0, HW::uartWireTime(runSize, baud) + 20ms);
    auto const failed = Uart::txFailed();
    Back       b{0, 0};
    if constexpr(loopbackWired) { b = receive(r, runSize, 10ms); }
    UC_LOG_I(
      "STREAMTO|UART reset under a run, repaired by the reader's look: restarts +{}, idle after {} "
      "us "
      "(the run's {} us on the wire), tx timeouts {}, txFailed {}, {} of {} bytes back",
      l1.restarts - l0.restarts,
      us(took),
      HW::uartWireTime(runSize, baud).count(),
      Uart::txTimeouts(),
      failed,
      b.got,
      runSize);
    judge(l1.restarts == l0.restarts + 1 && took < HW::uartWireTime(runSize, baud) + 5ms
            && Uart::txIdle() && Uart::txTimeouts() == timeouts && failed
            && (!loopbackWired || b.got < runSize),
          "a reset the reader repaired: the run in flight ends by its completion but not sent, "
          "counted, "
          "txFailed");
    runGoesOut(nextSize, "the next run");
}

/// The reader's look repairs INTE0 only for its own channel or a DMA reset: another channel's bit cleared (as an
/// abort of it holds it, RP2040-E13) stays cleared through the look, while the ring's own bit lost comes back.
void readerLeavesOtherInterruptEnables() {
    drain();
    using D          = Dma::Regs;
    auto const inte  = get<0>(apply(read(D::INTE0::inte0)));
    auto const txBit = 1U << static_cast<unsigned>(txCh);
    auto const rxBit = 1U << static_cast<unsigned>(Dma::Channel::ch1);
    apply(write(D::INTE0::inte0, inte & ~txBit));
    static_cast<void>(Uart::available());   // an empty look
    static_cast<void>(Uart::rxLost());      // a look
    bool const txLeft = (get<0>(apply(read(D::INTE0::inte0))) & txBit) == 0;
    apply(write(D::INTE0::inte0, inte & ~rxBit));
    static_cast<void>(Uart::rxLost());
    bool const rxBack = (get<0>(apply(read(D::INTE0::inte0))) & rxBit) != 0;
    apply(write(D::INTE0::inte0, inte));
    UC_LOG_I(
      "STREAMTO|reader's looks: another channel's cleared enable left {}, its own lost enable back "
      "{}",
      txLeft,
      rxBack);
    judge(txLeft && rxBack,
          "the reader repairs INTE0 for its own channel only: another channel's cleared bit stays "
          "cleared");
}

/// A dead channel under a peer that toggles CTS faster than the bound: each asserted phase lets characters out, the
/// FIFO runs dry, and then a toggle is no progress any more - found within the FIFO's drain and the bound, where a
/// toggle counted as progress would have hidden it for as long as the peer kept toggling.
[[maybe_unused]] void deadUnderToggles() {
    drain();
    send(++runNo, runSize);
    Clock::delay(cutAfter);
    auto const t0 = Clock::now();
    static_cast<void>(Dma::abort<txCh>());
    ++timeouts;
    bool on   = true;
    auto next = Clock::now() + 300us;
    while(Uart::txTimeouts() != timeouts && Clock::now() - t0 < 100ms) {
        static_cast<void>(Uart::txFree());
        if(Clock::now() >= next) {
            on = !on;
            cts(on);
            next = Clock::now() + 300us;
        }
    }
    auto const took = Clock::now() - t0;
    cts(true);
    untilIdle(t0, 120ms);
    // the FIFO's 32 characters at half time on the wire (the peer ready half the time), then the bound
    auto const within = 2 * HW::uartWireTime(32, baud) + stall + slack;
    UC_LOG_I(
      "STREAMTO|channel aborted, CTS toggled every 300 us: given up after {} us (within {} us), tx "
      "timeouts {}, "
      "txFailed {}",
      us(took),
      us(within),
      Uart::txTimeouts(),
      Uart::txFailed());
    judge(took >= stall && took <= within && Uart::txTimeouts() == timeouts && Uart::txFailed(),
          "a dead channel under a toggling peer: given up once the TX FIFO ran dry");
    runGoesOut(nextSize, "the next run");
}

/// A run held by the reader across a restart of the receive side: void. A DMA reset pulse with the run in the ring
/// and not committed; the reader's next look (rxLost()) finds the ring's channel reset and starts it again with the
/// ring emptied: readCommit() of the old run is refused, its elements counted dropped, nothing left to read.
[[maybe_unused]] void heldRunAcrossRestart() {
    drain();
    auto const l0 = Uart::rxLost();
    auto const r  = ++runNo;
    send(r, nextSize);
    untilIdle(Clock::now(), HW::uartWireTime(nextSize, baud) + 20ms);
    auto const end = Clock::now() + 10ms;
    while(Uart::available() < nextSize && Clock::now() < end) {}
    auto const s = Uart::readReserve();   // held, not committed
    apply(set(Kvasir::Rp::Block<Dma::Regs>::reset));
    apply(clear(Kvasir::Rp::Block<Dma::Regs>::reset));
    auto const l1        = Uart::rxLost();
    bool const committed = Uart::readCommit(s.size());
    auto const left      = Uart::available();
    UC_LOG_I(
      "STREAMTO|a run of {} held across a DMA reset: restarts +{}, dropped +{}, readCommit {}, {} "
      "left to read",
      s.size(),
      l1.restarts - l0.restarts,
      l1.dropped - l0.dropped,
      committed,
      left);
    judge(!s.empty() && l1.restarts == l0.restarts + 1 && l1.dropped == l0.dropped + nextSize
            && !committed && left == 0,
          "a run held across a restart is void: readCommit refused, its elements counted dropped");
    runGoesOut(nextSize, "the next run");
}

/// The ring's channel aborted behind the stream's back in the middle of a segment, after a short run came back:
/// Dma::abort clears EN, and CHAN_ABORT "clears the transfer counter" (RP2040 datasheet 2.5.5.3 md l.5721, RP2350
/// 12.6.8.3 md l.59241). That count of 0 is no segment's end: the reader is shown nothing new - read as one, the rest of
/// the segment (slots from a ring ago) was handed out as received - and its look finds the channel dead (EN clear)
/// and starts it again; the next run comes back.
void receiveChannelAborted() {
    constexpr std::size_t short_ = 16;   // fewer than a segment (128)
    drain();
    auto const l0 = Uart::rxLost();
    auto const r  = ++runNo;
    send(r, short_);
    untilIdle(Clock::now(), HW::uartWireTime(short_, baud) + 20ms);
    Back b{short_, 0};
    if constexpr(loopbackWired) { b = receive(r, short_, 10ms); }
    static_cast<void>(Dma::abort<Dma::Channel::ch1>());
    auto const count = Dma::remaining<Dma::Channel::ch1>() & countMask;
    auto const ch    = Dma::channelState<Dma::Channel::ch1>();
    auto const n     = Uart::available();   // nothing new: the look
    auto const l1    = Uart::rxLost();
    UC_LOG_I(
      "STREAMTO|receive channel aborted after {} of {} bytes back: TRANS_COUNT {}, EN {}, "
      "RING_SIZE {}; {} available, restarts +{}, dropped +{}",
      b.got,
      short_,
      count,
      ch.enabled,
      ch.ringBits,
      n,
      l1.restarts - l0.restarts,
      l1.dropped - l0.dropped);
    judge(b.got == short_ && b.bad == 0 && count == 0 && !ch.enabled && n == 0
            && l1.restarts == l0.restarts + 1 && l1.dropped == l0.dropped,
          "the receive channel aborted mid-segment: nothing stale shown, found dead and started "
          "again");
    runGoesOut(nextSize, "the next run");
}

/// The UART's receive DMA switched off (UARTDMACR.RXDMAE) while nothing arrives: the reader's next look finds the
/// receive side off and sets the UART up again (a restart), and the next run comes back.
void receiveDmaOff() {
    drain();
    auto const l0 = Uart::rxLost();
    apply(clear(Uart::Regs::UARTDMACR::rxdmae));
    auto const n  = Uart::available();
    auto const l1 = Uart::rxLost();
    bool const on = get<0>(apply(read(Uart::Regs::UARTDMACR::rxdmae))) != 0;
    UC_LOG_I("STREAMTO|receive DMA switched off: {} available, restarts +{}, RXDMAE {} again",
             n,
             l1.restarts - l0.restarts,
             on);
    judge(n == 0 && l1.restarts == l0.restarts + 1 && on,
          "the receive DMA switched off at the UART: the reader's look sets it up again");
    runGoesOut(nextSize, "the next run");
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    cts(true);   // before the first byte: without the override the pin's own level decides
    UC_LOG_I("187_uart_stream_tx_timeout: UART{} {} baud, {}; stall bound {} us",
             HW::UartConfig::instance,
             baud,
             std::string_view{withCts ? "CTS on GPIO2 (forced through INOVER)" : "no CTS"},
             stall.count());
    drain();

    runGoesOut(runSize, "a whole run");

    if constexpr(withCts) {
        // the peer holds CTS for 50 ms (40 bounds) in the middle of a run: waited out
        drain();
        auto const r     = ++runNo;
        auto const start = Clock::now();
        send(r, runSize);
        Clock::delay(cutAfter);
        cts(false);
        auto const held          = Clock::now() + 50ms;
        bool       idleWhileHeld = false;
        while(Clock::now() < held) { idleWhileHeld = idleWhileHeld || Uart::txIdle(); }
        auto const whileHeld = Uart::txTimeouts();
        cts(true);
        auto const took = untilIdle(start, 50ms + HW::uartWireTime(runSize, baud) + 20ms);
        Back       b{runSize, 0};
        if constexpr(loopbackWired) { b = receive(r, runSize, 10ms); }
        UC_LOG_I(
          "STREAMTO|CTS held 50 ms: tx timeouts {} while held, idle after {} us, {} of {} bytes "
          "back, {} wrong",
          whileHeld,
          us(took),
          b.got,
          runSize,
          b.bad);
        judge(!idleWhileHeld && whileHeld == 0 && Uart::txIdle() && Uart::txTimeouts() == 0
                && !Uart::txFailed() && b.got == runSize && b.bad == 0,
              "a peer that holds CTS is waited for: no timeout, the run finishes when it lets go");

        // CTS toggled every 3 ms (each off phase longer than the bound) through 1 KiB, and every 0.3 ms (faster than
        // the bound) through 256 bytes
        ctsToggled(1024, 3ms, "CTS every 3 ms");
        ctsToggled(256, 300us, "CTS every 0.3 ms");
    }

    // long interrupts (longer than the bound) while main polls: no give-up
    longInterrupts();

    // a completion interrupt that is no completion, and one that never comes although the run went
    forcedCompletion();
    lostInterruptEnable();

    // the completion and the give-up at the same moment
    raceStress();

    // lost completions: the channel aborted behind the driver's back (the count stops, its callback slot cleared)
    loseCompletion("channel aborted elsewhere", [] { static_cast<void>(Dma::abort<txCh>()); });
    if constexpr(withCts) { deadUnderToggles(); }

    // the UART reset under the run (pulsed): no TX request, the channel stalls with bytes left, UARTEN reads 0; the
    // receive side went down with it (counted for the reader)
    loseCompletion(
      "UART block reset",
      [] {
          apply(set(Kvasir::Rp::Block<Uart::Regs>::reset));
          apply(clear(Kvasir::Rp::Block<Uart::Regs>::reset));
      },
      false,
      false,
      true);
    if constexpr(withCts) {
        loseCompletion(
          "UART reset while the peer holds CTS",
          [] {
              apply(set(Kvasir::Rp::Block<Uart::Regs>::reset));
              apply(clear(Kvasir::Rp::Block<Uart::Regs>::reset));
          },
          false,
          true,
          true);
        loseCompletion(
          "UART disabled while the peer holds CTS",
          [] { apply(clear(Uart::Regs::UARTCR::uarten)); },
          false,
          true,
          true);
    }
    // the same reset found by the reader first: the run in flight then counts on the transmit side
    resetRepairedByReader();

    // the UART left enabled with its transmit side switched off: the channel stalls; set up again at the give-up, or
    // every later run would time out too
    loseCompletion("UARTCR.TXE cleared", [] { apply(clear(Uart::Regs::UARTCR::txe)); });
    loseCompletion("UARTDMACR.TXDMAE cleared", [] { apply(clear(Uart::Regs::UARTDMACR::txdmae)); });

    // the DMA held in reset: every channel and INTE0 gone; the watch takes it out of reset and writes the enable again
    // - the next run's completions prove it -, the reader's look starts the receive ring again
    loseCompletion(
      "DMA block held in reset",
      [] { apply(set(Kvasir::Rp::Block<Dma::Regs>::reset)); },
      true);

    // the receive side: a run held across a restart (the jumper's data needed), the receive DMA switched off
    if constexpr(loopbackWired) { heldRunAcrossRestart(); }
    receiveChannelAborted();
    receiveDmaOff();
    readerLeavesOtherInterruptEnables();

    judge(Uart::txTimeouts() == timeouts && !Uart::txFailed(),
          "every timeout counted, the stream in use again");
    UC_LOG_I("STREAMTO|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
