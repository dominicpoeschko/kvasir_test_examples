// 196_spi_polled_transfer: the queued SPI master's polled path. A request whose wire time is at most
// `pollUpTo` (QueueCoreDefaults: 4 us) and that would start at once goes through the PL022's FIFOs by the CPU
// inside submit() - no DMA, no interrupt - and its callback runs before submit() returns. Everything else goes by
// DMA as before. The SPI header with nothing attached: what comes back is whatever MISO reads. Judges itself:
// POLL|DONE|ok=..|fail=..
//
// What it shows
//   - a short request on an idle bus: done and called back inside submit(), CS up again before it returns
//   - one request per register access of a W5500-shaped part: a 3-byte header as `command`, between() under the same
//     CS, then the data - the shape net's W5500 and TC6 drivers send
//   - what stays on the DMA path: a request past pollUpTo, a short one behind a transfer on the wire, and one
//     submitted from a callback (it starts after the callback, so a chain of callbacks never nests)
//   - what the polled path saves: SysTick cycles of one register access (polled) against a 16-byte write (DMA),
//     minus the difference in wire time
#include "Board.hpp"
#include "Buses.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <core/Special.hpp>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/SPI/Client.hpp>
#include <kvasir/StartUp/StartUp.hpp>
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

// clk_peri / 8, mode 3: the W5500 boards' bus (common/Net.hpp). One bit is 8 processor cycles.
constexpr std::uint32_t spiHz = HW::clockSpeedValue / 8;
using SpiStack                = HW::SpiStack<spiHz, Kvasir::Hal::ClockMode::mode3>;

struct SpiTiming : Kvasir::SPI::QueueCoreDefaults {
    static constexpr Kvasir::Bus::QueueFeatures queueFeatures{.counters = true};   // transfers()
};

using Spi = Kvasir::SPI::SPIQueued<SpiStack::SpiConfig,
                                   Clock,
                                   SpiStack::Dma,
                                   Kvasir::SPI::QueuedDma<SpiStack::Dma,
                                                          SpiStack::Dma::Channel::ch0,
                                                          SpiStack::Dma::Channel::ch1,
                                                          SpiStack::Dma::Priority::low>,
                                   4,
                                   8,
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
using Result = Spi::Result;

constexpr auto spiSetup = Spi::setup(Kvasir::Hal::ClockMode::mode3, Kvasir::Units::hertz(spiHz));

std::array<std::byte, 3>  header{std::byte{0x00},
                                 std::byte{0x39},
                                 std::byte{0x00}};   // a W5500 header shape
std::array<std::byte, 1>  reg{};
std::array<std::byte, 16> block{};
std::array<std::byte, 256>
  big{};   // ~110-130 us of wire: surely still on it when the next submit comes

// per slot: callbacks, the last result, whether submit() had returned when the callback ran, and whether it ran in an
// interrupt (the DMA completion) or in thread mode (polled, inside submit())
constexpr std::size_t                     slots = 8;
std::array<std::uint32_t volatile, slots> calls{};
std::array<int volatile, slots>           results{};
std::array<bool volatile, slots>          afterReturn{};
std::array<bool volatile, slots>          inIsr{};
std::array<bool, slots>                   returned{};
std::uint32_t volatile betweens{};
bool volatile csIsLow{};

void csLow() {
    apply(clear(HW::Pin::spi_cs{}));
    csIsLow = true;
}

void csHigh() {
    apply(set(HW::Pin::spi_cs{}));
    csIsLow = false;
}

void between() { betweens = betweens + 1; }

constexpr Kvasir::SPI::Lines csLines{.select = &csLow, .deselect = &csHigh};
constexpr Kvasir::SPI::Lines csLinesBetween{.select   = &csLow,
                                            .deselect = &csHigh,
                                            .between  = &between};

template<std::size_t Slot>
void record(Result r) {
    calls[Slot]       = calls[Slot] + 1;
    results[Slot]     = static_cast<int>(r);
    afterReturn[Slot] = returned[Slot];
    inIsr[Slot]       = Kvasir::Core::exceptionNumber() != 0;
}

/// Submits into `Slot`, marking the moment submit() returned.
template<std::size_t Slot>
bool submit(Spi::Request r) {
    calls[Slot]    = 0;
    returned[Slot] = false;
    r.setup        = spiSetup;
    r.callback     = &record<Slot>;
    bool const ok  = Spi::submit(r);
    returned[Slot] = true;
    return ok;
}

/// Turns until `Slot` is called back (at most 50 ms).
template<std::size_t Slot>
bool waitFor() {
    auto const until = Clock::now() + 50ms;
    while(calls[Slot] == 0 && Clock::now() < until) { Spi::turn(); }
    return calls[Slot] == 1;
}

int ok{};
int fail{};

void judge(std::string_view what,
           bool             good) {
    UC_LOG_I("POLL|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
    (good ? ok : fail) += 1;
}

bool succeeded(std::size_t slot) { return results[slot] == static_cast<int>(Result::ok); }

/// SysTick runs on the processor clock (kvasir_config.hpp), 24 bits, counting down.
std::uint32_t cycles() { return apply(read(Kvasir::Systick::SystickRegs::CVR::current)); }

std::uint32_t since(std::uint32_t c0) { return (c0 - cycles()) & 0xFF'FFFFU; }

/// The median cycles from before submit() until the callback, over `rounds`.
template<std::size_t Slot>
std::uint32_t medianCycles(Spi::Request const& r) {
    constexpr std::size_t             rounds = 64;
    std::array<std::uint32_t, rounds> c{};
    for(auto& v : c) {
        auto const c0 = cycles();
        submit<Slot>(r);
        while(calls[Slot] == 0) {}
        v = since(c0);
    }
    std::ranges::nth_element(c, c.begin() + rounds / 2);
    return c[rounds / 2];
}

void shortOnIdle() {
    auto const before = Spi::transfers();
    bool const in     = submit<0>({.lines = csLines, .tx = header});
    judge(
      "a 3-byte write on an idle bus: polled - called back inside submit(), in thread mode, ok, CS "
      "up",
      in && calls[0] == 1 && !afterReturn[0] && !inIsr[0] && succeeded(0) && !csIsLow
        && Spi::transfers() == before + 1);
    UC_LOG_I(
      "POLL|short|3-byte write: {} callback(s), inside submit() {}, in an interrupt {}, result {}",
      calls[0],
      !afterReturn[0],
      inIsr[0],
      results[0]);
}

void oneRequestPerAccess() {
    betweens      = 0;
    bool const in = submit<1>({.lines = csLinesBetween, .command = header, .rx = std::span{reg}});
    judge("a W5500-shaped access as one request (3-byte command, between(), 1 byte read): polled",
          in && calls[1] == 1 && !afterReturn[1] && !inIsr[1] && succeeded(1) && betweens == 1);
    UC_LOG_I("POLL|access|command 3 B + read 1 B: inside submit() {}, between() {}, read {:#04x}",
             !afterReturn[1],
             betweens,
             std::to_integer<unsigned>(reg[0]));
}

void dmaCases() {
    // 16 bytes are 6.8 us of wire at clk_peri / 8: past pollUpTo. Its completion interrupt may still come before
    // submit() returns (a slow sanitize submit outlasts the wire time): judged by where the callback ran.
    bool const in = submit<2>({.lines = csLines, .tx = block});
    judge("a 16-byte write: past pollUpTo, by DMA - called back from the completion interrupt",
          in && waitFor<2>() && inIsr[2] && succeeded(2));

    // a short one behind a long one waits in the queue
    submit<3>({.lines = csLines, .tx = big});
    bool const queuedIn = submit<4>({.lines = csLines, .tx = header});
    bool const waited   = calls[4] == 0;
    judge("a short write behind a transfer on the wire: queued, by DMA after it",
          queuedIn && waited && waitFor<3>() && waitFor<4>() && inIsr[4] && succeeded(4));

    // a short one from a callback starts after the callback: no nesting
    static bool innerDoneInside{};
    innerDoneInside = false;
    calls[5]        = 0;
    calls[6]        = 0;
    returned[6]     = false;
    Spi::Request outer{.setup = spiSetup, .lines = csLines, .tx = header};
    outer.callback = [](Result r) {
        record<5>(r);
        submit<6>({.lines = csLines, .tx = header});
        innerDoneInside = calls[6] != 0;
    };
    Spi::submit(outer);
    judge("a short write submitted from a callback: not polled inside it, by DMA after it",
          calls[5] == 1 && !innerDoneInside && waitFor<6>() && inIsr[6] && succeeded(6));
}

void cost() {
    auto const access
      = medianCycles<1>({.lines = csLinesBetween, .command = header, .rx = std::span{reg}});
    auto const write = medianCycles<2>({.lines = csLines, .tx = block});
    // the 16-byte write has 12 bytes more on the wire than the access: 12 x 8 bits x 8 cycles
    constexpr std::uint32_t extraWire = 12U * 8U * 8U;
    UC_LOG_I(
      "POLL|cost|register access (polled) {} cycles, 16-byte write (DMA) {} cycles, {} of it extra "
      "wire",
      access,
      write,
      extraWire);
    judge("the polled access costs less than the DMA write without its extra wire",
          access + extraWire < write);
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("196_spi_polled_transfer: SPI{} at {} Hz mode 3, pollUpTo {} us, nothing attached",
             SpiStack::SpiConfig::instance,
             spiSetup.hz,
             static_cast<std::uint32_t>(Spi::Core::pollUpTo.count()));
    for(std::size_t i = 0; i != block.size(); ++i) { block[i] = static_cast<std::byte>(i); }
    auto const until = Clock::now() + 200ms;   // the boot's log lines out
    while(Clock::now() < until) { Startup::runChipEntries<Kvasir::Hook::MainLoop>(); }

    shortOnIdle();
    oneRequestPerAccess();
    dmaCases();
    cost();
    UC_LOG_I("POLL|DONE|ok={}|fail={}", ok, fail);

    while(true) {
        Spi::turn();
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
