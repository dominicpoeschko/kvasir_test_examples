// 105_bus_cancel: cancelling queued bus requests, and requests with a deadline (kvasir_devices BusTypes.hpp, the
// queued SPI and I2C masters with `queueFeatures{.cancel, .deadlines}`, one switch struct on both). The SPI header with
// nothing attached gives transfers long enough to cancel on the wire; the I2C header gives probes to cancel in the
// queue. Judges itself: CANCEL|DONE|ok=..|fail=..
//
// What it shows
//   - submitTracked() -> Kvasir::Bus::Ticket, cancel(ticket) -> removed / stopping / tooLate
//   - an SPI transfer cancelled on the wire: the DMA stopped at once (removed), CS up, its buffer untouched after the
//     callback (cancelled)
//   - a queued SPI request cancelled before it starts: its callback (cancelled) runs inside cancel(), it never goes
//     on the wire (the queue's transfers() count)
//   - Request::deadline: a request stuck behind a long one completes `timedOut` without going out
//   - abortable = false: a transfer on the wire that must not be cut runs to its end, cancel() says tooLate
//   - I2C: a queued probe cancelled before it starts; a long read cancelled on the wire (stopping, then cancelled
//     from the interrupt) where a part answers, tooLate where nothing does
//   - one queue core under both buses (kvasir_devices Bus/): the same tickets, tombstones, deadlines, callback rule
//     and dead-bus rule - a cancel or a deadline cut leaves the dead-bus streak alone on both buses, and a request
//     resubmitted from a `timedOut` callback runs after it, each with exactly one callback
//   - exactly one callback per accepted request, always
#include "Board.hpp"
#include "Buses.hpp"

#include <array>
#include <chip/rp_common/I2CQueued.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/BusTypes.hpp>
#include <kvasir/Devices/SPI/Client.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace HW {
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutput(Pin::led{}), makeOutputInitHigh(Pin::spi_cs{}));
};
}   // namespace HW

// SPI: 250 kHz, nothing attached: 4096 bytes are ~131 ms on the wire
constexpr std::uint32_t spiHz = 250'000;
using SpiStack                = HW::SpiStack<spiHz, Kvasir::Hal::ClockMode::mode0>;

struct SpiTiming : Kvasir::SPI::QueueCoreDefaults {
    // counters on: transfers() tells what reached the wire
    static constexpr Kvasir::Bus::QueueFeatures queueFeatures{.counters  = true,
                                                              .cancel    = true,
                                                              .deadlines = true};
};

using Spi = Kvasir::SPI::SPIQueued<SpiStack::SpiConfig,
                                   Clock,
                                   SpiStack::Dma,
                                   Kvasir::SPI::QueuedDma<SpiStack::Dma,
                                                          SpiStack::Dma::Channel::ch0,
                                                          SpiStack::Dma::Channel::ch1,
                                                          SpiStack::Dma::Priority::low>,
                                   8,
                                   16,
                                   SpiTiming>;

// I2C: the board's header, tickets and deadlines
struct I2cConfig : HW::I2cConfig<400'000> {
    static constexpr Kvasir::Bus::QueueFeatures queueFeatures{.cancel = true, .deadlines = true};
};

using I2c = Kvasir::I2C::I2CBehaviorQueued<I2cConfig, Clock, 8, 16>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         SpiStack::Dma,
                                         Spi,
                                         I2c>;

namespace {
using Kvasir::Bus::Cancel;
using SpiResult = Spi::Result;
using I2cResult = I2c::Result;

constexpr std::size_t            longBytes = 4096;
std::array<std::byte, longBytes> rx{};
std::array<std::byte, 16>        small{};

// what each request's one callback said, by slot; -1: no callback yet
constexpr int                   slots = 16;
std::array<int volatile, slots> results{};
std::array<int volatile, slots> calls{};

void record(int       slot,
            SpiResult r) {
    results[static_cast<std::size_t>(slot)] = static_cast<int>(r);
    calls[static_cast<std::size_t>(slot)]   = calls[static_cast<std::size_t>(slot)] + 1;
}

void recordI2c(int       slot,
               I2cResult r) {
    results[static_cast<std::size_t>(slot)] = static_cast<int>(r);
    calls[static_cast<std::size_t>(slot)]   = calls[static_cast<std::size_t>(slot)] + 1;
}

constexpr auto spiSetup = Spi::setup(Kvasir::Hal::ClockMode::mode0, Kvasir::Units::hertz(spiHz));

constexpr Kvasir::SPI::Lines lines = Kvasir::SPI::ChipSelect<HW::Pin::spi_cs>::lines;

template<int Slot>
Spi::Request spiRead(std::span<std::byte> into) {
    Spi::Request r{};
    r.setup    = spiSetup;
    r.lines    = lines;
    r.rx       = into;
    r.callback = [](SpiResult res) { record(Slot, res); };
    return r;
}

template<int Slot>
I2c::Request i2cRead(std::uint8_t         address,
                     std::span<std::byte> into) {
    I2c::Request r{};
    r.address     = address;
    r.receiveData = into;
    r.callback    = [](I2cResult res) { recordI2c(Slot, res); };
    return r;
}

void turnFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

bool waitFor(int                       slot,
             std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(calls[static_cast<std::size_t>(slot)] == 0 && Clock::now() < until) {
        Startup::run<Kvasir::Hook::MainLoop>();
    }
    return calls[static_cast<std::size_t>(slot)] != 0;
}

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("CANCEL|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

constexpr int cancelled = static_cast<int>(SpiResult::cancelled);
constexpr int spiOk     = static_cast<int>(SpiResult::ok);
constexpr int timedOut  = static_cast<int>(SpiResult::timedOut);
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "105_bus_cancel: SPI {} Hz with nothing attached, I2C 400 kHz, tickets and deadlines on both",
      spiHz);
    for(auto& r : results) { r = -1; }

    auto const spiStreak0 = Spi::consecutiveFailures();

    // 1. SPI on the wire: cancel 10 ms into ~131 ms
    {
        auto const t = Spi::submitTracked(spiRead<0>(rx));
        turnFor(10ms);
        auto const c = Spi::cancel(t);
        for(auto& b : rx) { b = std::byte{0xA5}; }   // the buffer is ours again after the callback
        turnFor(200ms);
        bool untouched = true;
        for(auto const b : rx) { untouched = untouched && b == std::byte{0xA5}; }
        UC_LOG_I("CANCEL|spi in flight: cancel -> {}, result {}, rx untouched {}",
                 static_cast<unsigned>(c),
                 results[0],
                 untouched);
        judge(c == Cancel::removed && results[0] == cancelled && calls[0] == 1 && untouched,
              "SPI on the wire: removed at once, cancelled, the DMA really stopped");
    }

    // 2. SPI queued: A long, B and C small; cancel B before it starts
    {
        auto const before = Spi::transfers();
        (void)Spi::submitTracked(spiRead<1>(rx));
        auto const b = Spi::submitTracked(spiRead<2>(small));
        (void)Spi::submitTracked(spiRead<3>(small));
        auto const c      = Spi::cancel(b);
        bool const atOnce = calls[2] == 1 && results[2] == cancelled;
        (void)waitFor(3, 500ms);
        auto const onWire = Spi::transfers() - before;
        UC_LOG_I(
          "CANCEL|spi queued: B {} (callback at once {}), A {}, C {}, {} transfer(s) on the wire",
          static_cast<unsigned>(c),
          atOnce,
          results[1],
          results[3],
          onWire);
        judge(c == Cancel::removed && atOnce && results[1] == spiOk && results[3] == spiOk
                && onWire == 2,
              "SPI queued: B removed before start, A and C succeeded, 2 transfers");
    }

    // 3. SPI deadline: D (deadline now + 20 ms) behind a 131 ms transfer
    {
        auto const before = Spi::transfers();
        (void)Spi::submitTracked(spiRead<4>(rx));
        auto d     = spiRead<5>(small);
        d.deadline = Clock::now() + 20ms;
        (void)Spi::submitTracked(d);
        auto const start = Clock::now();
        (void)waitFor(5, 500ms);
        auto const after
          = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
        (void)waitFor(4, 500ms);
        auto const onWire = Spi::transfers() - before;
        UC_LOG_I("CANCEL|spi deadline: D {} after {}, {} transfer(s) on the wire",
                 results[5],
                 after,
                 onWire);
        judge(results[5] == timedOut && onWire == 1 && after < 60ms,
              "SPI deadline: D timedOut in time, never started");
    }

    // the dead-bus streak: neither the cancel on the wire (1) nor the deadline (3) moved it
    {
        auto const s = Spi::consecutiveFailures();
        UC_LOG_I("CANCEL|streak|spi: {} before the cancel, {} after it and the deadline",
                 spiStreak0,
                 s);
        judge(s == spiStreak0, "SPI streak: a cancel and a deadline cut leave it");
    }

    // 4. SPI not abortable: runs to its end
    {
        auto e       = spiRead<6>(rx);
        e.abortable  = false;
        auto const t = Spi::submitTracked(e);
        turnFor(10ms);
        auto const c = Spi::cancel(t);
        (void)waitFor(6, 500ms);
        UC_LOG_I("CANCEL|spi not abortable: cancel -> {}, result {}",
                 static_cast<unsigned>(c),
                 results[6]);
        judge(c == Cancel::tooLate && results[6] == spiOk,
              "SPI not abortable: tooLate, it ran to its end");
        judge(Spi::cancel(t) == Cancel::tooLate && calls[6] == 1,
              "a completed request: tooLate, no second callback");
    }

    // 5. I2C queued: four 1-byte probes of 0x5F back to back, the fourth cancelled before it starts
    {
        std::array<std::array<std::byte, 1>, 4> one{};
        (void)I2c::submitTracked(i2cRead<7>(0x5F, one[0]));
        (void)I2c::submitTracked(i2cRead<8>(0x5F, one[1]));
        (void)I2c::submitTracked(i2cRead<9>(0x5F, one[2]));
        auto const fourth = I2c::submitTracked(i2cRead<10>(0x5F, one[3]));
        auto const c      = I2c::cancel(fourth);
        bool const atOnce = calls[10] == 1 && results[10] == static_cast<int>(I2cResult::cancelled);
        (void)waitFor(9, 200ms);
        UC_LOG_I("CANCEL|i2c queued: probe 4 {} (at once {}), probes 1-3 {} {} {}",
                 static_cast<unsigned>(c),
                 atOnce,
                 results[7],
                 results[8],
                 results[9]);
        judge(c == Cancel::removed && atOnce && calls[7] == 1 && calls[8] == 1 && calls[9] == 1
                && results[9] != static_cast<int>(I2cResult::cancelled),
              "I2C queued: probe 4 removed before start, probes 1-3 answered once each");
    }

    // 6. I2C on the wire: a 64-byte read of 0x70 (a TCA9548A on the Feather bench answers there: its control byte,
    //    over and over; a board without one NAKs), cancelled at once
    {
        std::array<std::byte, 64> buf{};
        auto const                before = I2c::consecutiveFailures();
        auto const                t      = I2c::submitTracked(i2cRead<11>(0x70, buf));
        auto const                c      = I2c::cancel(t);
        (void)waitFor(11, 200ms);
        auto const r = results[11];
        UC_LOG_I("CANCEL|i2c in flight: cancel -> {}, result {}", static_cast<unsigned>(c), r);
        // what cancel() said and what the callback said must agree: stopping -> cancelled, or the NAK that came first;
        // removed -> cancelled (a bus that had not started it: the Pico's header has no pull-ups, SDA reads low and
        // the driver starts nothing); tooLate -> anything but cancelled
        auto constexpr cancelled2 = static_cast<int>(I2cResult::cancelled);
        bool const consistent
          = (c == Cancel::stopping && (r == cancelled2 || r == static_cast<int>(I2cResult::nack)))
         || (c == Cancel::removed && r == cancelled2) || (c == Cancel::tooLate && r != cancelled2);
        judge(consistent && calls[11] == 1, "I2C: what cancel() said and the one callback agree");
        // a cancelled request leaves the dead-bus streak (Bus/DeadBus.hpp); a NAK that came first resets it
        auto const after = I2c::consecutiveFailures();
        UC_LOG_I("CANCEL|streak|i2c: {} before, {} after (result {})", before, after, r);
        bool const worked
          = r == static_cast<int>(I2cResult::nack) || r == static_cast<int>(I2cResult::ok);
        judge(worked ? after == 0 : after == before,
              "I2C streak: a cancel leaves it, a NAK resets it");
    }

    // 7. I2C: a request already past its deadline, whose timedOut callback resubmits a probe at once: the probe runs
    //    after the callback (NAKed on the Feather; failed by the stuck-bus recovery on the Pico), one callback each
    {
        std::array<std::byte, 1>        one{};
        static std::array<std::byte, 1> again{};
        auto                            x = i2cRead<12>(0x5F, one);
        x.deadline                        = Clock::now() - 1ms;
        x.callback                        = [](I2cResult res) {
            recordI2c(12, res);
            (void)I2c::submitTracked(i2cRead<13>(0x5F, again));
        };
        (void)I2c::submitTracked(x);
        (void)waitFor(13, 3000ms);
        UC_LOG_I("CANCEL|resubmit|i2c: {} callbacks for 2 requests, results {} {}",
                 calls[12] + calls[13],
                 results[12],
                 results[13]);
        judge(calls[12] == 1 && results[12] == static_cast<int>(I2cResult::timedOut)
                && calls[13] == 1,
              "I2C: a resubmit from a timedOut callback runs after it, one callback each");
    }

    int total = 0;
    for(auto const n : calls) { total += n; }
    UC_LOG_I("CANCEL|callbacks: {} for 14 requests", total);
    judge(total == 14, "exactly one callback per accepted request");
    UC_LOG_I("CANCEL|DONE|ok={}|fail={}", ok, fail);

    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
