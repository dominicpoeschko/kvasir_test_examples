// 148_spi_client: what a driver on the queued SPI master uses (kvasir_devices SPI/Client.hpp) - its chip select as
// `Kvasir::SPI::ChipSelect<Cs>` and one frame in flight as `Kvasir::SPI::OneFrame<Master>`. The SPI header with
// nothing attached clocks frames as with a part on it. Judges itself: SPI_CLIENT|DONE|ok=..|fail=..
//
// What it shows
//   - ChipSelect<Cs>::lines: CS low while the frame is on the wire, high after it (read back from the pin);
//     release() in the constructor's place; ChipSelect<Cs, false> leaves CS low after the frame
//   - OneFrame: start -> running -> take() = ok once, then idle
//   - a second start while the frame runs is refused, and nothing more goes on the wire
//   - a submit the master refuses (its queue full): start() false, state left idle; refuse() turns it into a failed
//     frame for the loop, and the next start after it goes again
//   - a frame the master fails (its deadline passed, `timedOut`) is `failed`, and the next one is ok again
//   - one verdict per accepted frame
#include "Board.hpp"
#include "Buses.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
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

// 250 kHz with nothing attached: 4096 bytes are ~131 ms on the wire
constexpr std::uint32_t spiHz = 250'000;
using SpiStack                = HW::SpiStack<spiHz, Kvasir::Hal::ClockMode::mode0>;

// deadlines on: a frame stuck behind a long one ends `timedOut`, the failure this example provokes;
// counters on: transfers() tells what reached the wire
struct SpiTiming : Kvasir::SPI::QueueCoreDefaults {
    static constexpr Kvasir::Bus::QueueFeatures queueFeatures{.counters = true, .deadlines = true};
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

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         SpiStack::Dma,
                                         Spi>;

namespace {
using Cs    = Kvasir::SPI::ChipSelect<HW::Pin::spi_cs>;
using Frame = Kvasir::SPI::OneFrame<Spi>;
using Poll  = Frame::Poll;

constexpr auto spiSetup = Spi::setup(Kvasir::Hal::ClockMode::mode0, Kvasir::Units::hertz(spiHz));

constexpr std::size_t            longBytes = 4096;
std::array<std::byte, longBytes> rx{};
std::array<std::byte, 16>        small{};

Spi::Request frameOf(std::span<std::byte> into) {
    Spi::Request r{};
    r.setup = spiSetup;
    r.lines = Cs::lines;
    r.rx    = into;
    return r;
}

/// A request outside any OneFrame (filling the queue): its callback does nothing.
Spi::Request filler() {
    auto r     = frameOf(small);
    r.callback = [](Spi::Result) {};
    return r;
}

bool csHigh() { return get<0>(apply(read(HW::Pin::spi_cs{}))); }

/// Turns the loop until the frame has a verdict (or `limit` passed); whether CS was seen low meanwhile.
struct Waited {
    Poll poll{Poll::running};
    bool sawCsLow{};
};

Waited waitFor(Frame&                    f,
               std::chrono::milliseconds limit) {
    Waited     w{};
    auto const until = Clock::now() + limit;
    while(Clock::now() < until) {
        w.poll = f.take();
        if(w.poll != Poll::running) { return w; }
        w.sawCsLow = w.sawCsLow || !csHigh();
        Startup::run<Kvasir::Hook::MainLoop>();
    }
    return w;
}

std::uint32_t ok   = 0;
std::uint32_t fail = 0;
// accepted starts against the verdicts take() gave for them
std::uint32_t started  = 0;
std::uint32_t verdicts = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("SPI_CLIENT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

bool start(Frame&       f,
           Spi::Request r) {
    bool const accepted = f.start(r);
    if(accepted) { ++started; }
    return accepted;
}

Poll counted(Waited const& w) {
    if(w.poll == Poll::ok || w.poll == Poll::failed) { ++verdicts; }
    return w.poll;
}

constexpr std::string_view name(Poll p) {
    switch(p) {
    case Poll::idle:    return "idle";
    case Poll::running: return "running";
    case Poll::ok:      return "ok";
    case Poll::failed:  return "failed";
    }
    return "?";
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I("148_spi_client: SPI {} Hz with nothing attached, {} byte frames", spiHz, longBytes);
    Cs::release();

    Frame f{};

    // 1. one frame: running, CS low on the wire, ok once, CS high after, then idle
    {
        bool const accepted = start(f, frameOf(rx));
        bool const running  = f.running();
        auto const w        = waitFor(f, 500ms);
        auto const after    = f.take();
        UC_LOG_I(
          "SPI_CLIENT|frame: accepted {}, running {}, verdict {}, CS low on the wire {}, CS high "
          "after {}, "
          "then {}",
          accepted,
          running,
          name(counted(w)),
          w.sawCsLow,
          csHigh(),
          name(after));
        judge(accepted && running && w.poll == Poll::ok && w.sawCsLow && csHigh()
                && after == Poll::idle,
              "ChipSelect + OneFrame: CS low on the wire, high after, ok once, then idle");
    }

    // 2. a second start while the frame runs is refused, nothing more goes on the wire
    {
        auto const before = Spi::transfers();
        bool const first  = start(f, frameOf(rx));
        bool const second = f.start(frameOf(small));
        auto const w      = waitFor(f, 500ms);
        auto const onWire = Spi::transfers() - before;
        UC_LOG_I(
          "SPI_CLIENT|second start: first {}, second {}, verdict {}, {} transfer(s) on the wire",
          first,
          second,
          name(counted(w)),
          onWire);
        judge(first && !second && w.poll == Poll::ok && onWire == 1,
              "a second start while running is refused, one transfer");
    }

    // 3. the master's queue full: start() refused and left idle, refuse() makes it failed, the next goes again
    {
        Frame long_{};
        (void)start(long_, frameOf(rx));   // on the wire for ~131 ms
        int filled = 0;
        while(Spi::submit(filler())) { ++filled; }
        bool const refused   = !f.start(frameOf(small));
        auto const leftAlone = f.take();
        f.refuse();
        auto const afterRefuse = f.take();
        auto const longDone    = counted(waitFor(long_, 500ms));
        // the queued smalls go next; give the queue room before the next start
        auto const until = Clock::now() + 50ms;
        while(Clock::now() < until) { Startup::run<Kvasir::Hook::MainLoop>(); }
        bool const again = start(f, frameOf(small));
        auto const w     = waitFor(f, 500ms);
        UC_LOG_I(
          "SPI_CLIENT|queue full: {} queued behind, start refused {}, state {}, after refuse() {}, "
          "then {}",
          filled,
          refused,
          name(leftAlone),
          name(afterRefuse),
          name(counted(w)));
        judge(filled > 0 && refused && leftAlone == Poll::idle && afterRefuse == Poll::failed
                && longDone == Poll::ok && again && w.poll == Poll::ok,
              "a refused submit: idle, refuse() -> failed, the next start ok");
    }

    // 4. a frame the master fails: its deadline passes behind a long one -> failed; the next one is ok
    {
        Frame long_{};
        (void)start(long_, frameOf(rx));
        auto late           = frameOf(small);
        late.deadline       = Clock::now() + 10ms;
        bool const accepted = start(f, late);
        auto const w        = waitFor(f, 500ms);
        auto const verdict  = counted(w);
        (void)counted(waitFor(long_, 500ms));
        bool const again = start(f, frameOf(small));
        auto const next  = counted(waitFor(f, 500ms));
        UC_LOG_I("SPI_CLIENT|failed frame: accepted {}, verdict {}, the next {}",
                 accepted,
                 name(verdict),
                 name(next));
        judge(accepted && verdict == Poll::failed && again && next == Poll::ok,
              "a timed-out frame is failed, the next one ok");
    }

    UC_LOG_I("SPI_CLIENT|verdicts: {} for {} accepted frames", verdicts, started);
    judge(verdicts == started, "one verdict per accepted frame");
    UC_LOG_I("SPI_CLIENT|DONE|ok={}|fail={}", ok, fail);

    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
