// 209_pio_spi_queued: the W5500 on a queued SPI master made of a PIO state machine (chip_rp_common PioSpiQueued.hpp).
//
// The same front and QueueCore as SPIQueued (the PL022's): requests with a command, data, CS lines and a callback;
// short ones polled inside submit(), long ones by DMA. The difference is where MISO is sampled: during the next bit,
// 5 or 6 machine cycles after the falling edge that put it out, chosen at compile time from the board's measured
// round trip (here 14..18 ns, 208_w5500_pio_spi_probe) - the PL022 samples at the rising edge and, on this board,
// cannot read the W5500 above ~42 MHz.
//
// What it shows
//   - PioSpiQueued<Config, Clock, Dma, QueuedDma<...>, Depth, CallbackSize, Timing> in a Startup list beside its DMA:
//     the machine, its pins (SCK side-set, MOSI out, MISO in with the synchroniser bypassed) and the two channels
//   - Spi::setup(mode3, ceiling): one rate (clk_sys / 4, 37.5 MHz here) and mode 3; another mode or a ceiling below
//     the rate is a compile error (onlyMode3OnThePioSpiMaster / rateOutOfReach)
//   - a register read (3-byte command + 1 byte): polled, called back inside submit()
//   - a 264-byte pattern written into socket 0's TX buffer and read back by DMA (one request each), and read back again
//     in 4-byte polled requests; overruns() counts frames the machine stalled in (reported failed, never wrong)
//
// Expected log: PIOSPIQ|CHECK lines, then PIOSPIQ|DONE|ok=N|fail=0 each round.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/PioSpiQueued.hpp>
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
    static constexpr auto initStepPinConfig = list(makeOutput(Pin::led{}),
                                                   makeOutputInitHigh(Pin::eth_cs{}),
                                                   makeOutputInitHigh(Pin::eth_rst{}));
};

struct DmaConfig {
    static constexpr auto numberOfChannels     = 2;
    static constexpr auto callbackFunctionSize = 8;   // the RX completion's generation
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

struct EthPioSpiConfig {
    static constexpr auto clockSpeed  = HW::clockSpeedValue;
    static constexpr auto pioInstance = 0;
    static constexpr auto smInstance  = 0;
    using Sck                         = Pin::eth_sck;
    using Mosi                        = Pin::eth_mosi;
    using Miso                        = Pin::eth_miso;
    // measured on this board by 208_w5500_pio_spi_probe: MISO changes 14..18 ns after the falling edge
    static constexpr std::chrono::nanoseconds misoRoundTripMin{14};
    static constexpr std::chrono::nanoseconds misoRoundTripMax{18};
};
}   // namespace HW

struct SpiTiming : Kvasir::SPI::PioSpiTiming {
    static constexpr Kvasir::Bus::QueueFeatures queueFeatures{.counters
                                                              = true};   // transfers(), overruns()
};

using Spi = Kvasir::SPI::PioSpiQueued<
  HW::EthPioSpiConfig,
  Clock,
  HW::Dma,
  Kvasir::SPI::
    QueuedDma<HW::Dma, HW::Dma::Channel::ch0, HW::Dma::Channel::ch1, HW::Dma::Priority::low>,
  4,
  8,
  SpiTiming>;

static_assert(Spi::rateHz == HW::clockSpeedValue / 4,
              "the machine runs four cycles a bit at divider 1");
static_assert(Spi::sampleLag == 5,
              "at 150 MHz and a 14..18 ns round trip the sample is 5 cycles (33 ns) after");

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         HW::Dma,
                                         Spi>;

namespace {
using Result = Spi::Result;

// the W5500's ceiling (datasheet 1.1.0, 5.5.4: 80 MHz) - the bus gives it its one rate
constexpr auto spiSetup
  = Spi::setup(Kvasir::Hal::ClockMode::mode3, Kvasir::Units::hertz(80'000'000));

constexpr std::byte controlCommonRead{0x00};   // block 00000, read, variable length (datasheet 2.2)
constexpr std::byte controlTxBufRead{0x10};    // block 00010: socket 0's TX buffer
constexpr std::byte controlTxBufWrite{0x14};
constexpr std::uint16_t versionr = 0x0039;   // reads 4 (datasheet 3.1)

constexpr std::size_t patternLen  = 264;
constexpr auto        roundPeriod = 5s;
constexpr auto        replyBound  = 50ms;

std::array<std::byte, 3>          command{};
std::array<std::byte, patternLen> pattern{};
std::array<std::byte, patternLen> readBack{};
std::array<std::byte, 4>          small{};

Result volatile lastResult{Result::failed};
bool volatile done{};

void csLow() { apply(clear(HW::Pin::eth_cs{})); }

void csHigh() { apply(set(HW::Pin::eth_cs{})); }

constexpr Kvasir::SPI::Lines csLines{.select = &csLow, .deselect = &csHigh};

void header(std::uint16_t address,
            std::byte     control) {
    command[0] = static_cast<std::byte>(address >> 8U);
    command[1] = static_cast<std::byte>(address & 0xFFU);
    command[2] = control;
}

/// One request to its callback (turning the bus), at most replyBound.
Result run(Spi::Request r) {
    done       = false;
    r.setup    = spiSetup;
    r.lines    = csLines;
    r.command  = command;
    r.callback = [](Result res) {
        lastResult = res;
        done       = true;
    };
    if(!Spi::submit(r)) { return Result::failed; }
    auto const deadline = Clock::now() + replyBound;
    while(!done && Clock::now() < deadline) { Spi::turn(); }
    if(!done) {
        UC_LOG_W("PIOSPIQ|no callback within {}", replyBound);
        return Result::failed;
    }
    return lastResult;
}

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("PIOSPIQ|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("PIOSPIQ|CHECK|{}|FAIL", what);
    }
}

void resetChip() {
    apply(clear(HW::Pin::eth_rst{}));
    auto t = Clock::now() + 1ms;   // TRC >= 500 us (datasheet 5.5.2)
    while(Clock::now() < t) {}
    apply(set(HW::Pin::eth_rst{}));
    t = Clock::now() + 5ms;   // TPL <= 1 ms
    while(Clock::now() < t) {}
}

void round(std::uint8_t seed) {
    resetChip();
    auto const overrunsBefore = Spi::overruns();

    header(versionr, controlCommonRead);
    std::array<std::byte, 1> version{};
    auto const               rv = run({.rx = version});
    judge(rv == Result::ok && version[0] == std::byte{4}, "VERSIONR reads 4 (polled)");

    for(std::size_t i = 0; i < patternLen; ++i) {
        pattern[i] = static_cast<std::byte>((i * 167U) ^ (i >> 3U) ^ seed);
    }
    header(0, controlTxBufWrite);
    judge(run({.tx = pattern}) == Result::ok, "264-byte pattern written (DMA)");

    readBack.fill(std::byte{0});
    header(0, controlTxBufRead);
    auto const rr = run({.rx = readBack});
    judge(rr == Result::ok && readBack == pattern, "264-byte pattern read back by DMA");

    bool smallOk = true;
    for(std::size_t a = 0; a < patternLen; a += small.size()) {
        header(static_cast<std::uint16_t>(a), controlTxBufRead);
        small.fill(std::byte{0});
        if(run({.rx = small}) != Result::ok
           || !std::equal(small.begin(),
                          small.end(),
                          pattern.begin() + static_cast<std::ptrdiff_t>(a)))
        {
            smallOk = false;
        }
    }
    judge(smallOk, "the pattern read back in 4-byte polled requests");

    judge(Spi::overruns() == overrunsBefore, "no frame stalled in the machine");
    UC_LOG_I("PIOSPIQ|DONE|ok={}|fail={}|transfers {}|overruns {}",
             ok,
             fail,
             Spi::transfers(),
             Spi::overruns());
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "209_pio_spi_queued: the W5500 on PIO{} SM{}, {} Hz, MISO sampled {} cycles after the "
      "falling edge",
      HW::EthPioSpiConfig::pioInstance,
      HW::EthPioSpiConfig::smInstance,
      Spi::rateHz,
      Spi::sampleLag);

    HW::Every<Clock> tick{roundPeriod};
    std::uint8_t     seed  = 0;
    bool             first = true;
    while(true) {
        if(first || tick.due()) {
            first = false;
            apply(toggle(HW::Pin::led{}));
            round(seed);
            seed = static_cast<std::uint8_t>(seed + 0x3B);
        }
        StackProtector::turn();
        Spi::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
