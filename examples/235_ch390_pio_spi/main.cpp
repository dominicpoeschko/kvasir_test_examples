// 235_ch390_pio_spi: a WCH CH390 (an SPI Ethernet controller module on the board's Ethernet-module pins) on the PIO
// SPI master at 50 MHz - three machine cycles a bit at 150 MHz, a rate the PL022 cannot make from this clock (it
// divides by even numbers: 37.5, then 75 MHz).
//
// The CH390 takes SPI mode 3 at 50 MHz typical, 72 MHz at most (CH390 datasheet V1.8, 9.4.1 Table 9-5, T1), and puts
// MISO out 2..6.5 ns after a falling edge (T6). PioSpiQueued samples each bit during the next one, at the cycle its
// config's round trip (misoRoundTripMin/Max: T6 plus the leads, as the machine sees the pin) leaves inside the bit.
//
// What it shows
//   - PioSpiQueued with `cyclesPerBit = 3`: SCK = clk_sys / 3, low one cycle and high two; Spi::rateHz and the sample
//     cycle (Spi::sampleLag) checked by static_asserts, the hardware half against the queued core's contract
//     (Kvasir::SPI::QueueHw)
//   - Spi::setup(mode3, the CH390's typical 50 MHz): the bus's one rate fits it
//   - the CS line in the request's Lines, as the CH390 driver has it: one CS window a register access or memory burst
//   - polled register accesses: the identity (VID 1C00h, PID 9151h, CHIPR 2Bh; DS 5.22-5.24) and the 8 multicast
//     hash registers (MAR, 16h-1Dh, DS 5.17) written and read back with a pattern
//   - DMA writes: 1514 bytes into the transmit memory (MWCMD, DS 5.47), the chip's write address (MWRL/H, DS 5.48)
//     moved by exactly that many
//   - DMA reads: 1024 bytes of the receive memory (MRCMD, DS 5.44; reception off, RCR.RXEN = 0 after the reset, DS
//     5.6, so the memory stands still) read twice by DMA and once in 4-byte polled requests, all three alike, and the
//     read address (MRRL/H, DS 5.45) moved by 1024
//   - the chip's own count of CS windows that ended inside a byte (ALNCR, DS 5.34) at 0, and no frame stalled in the
//     machine (Spi::overruns())
//
// Expected log: CH390PIO|CHECK lines, then CH390PIO|DONE|ok=N|fail=0 each round.
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <chip/rp_common/PioSpiQueued.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/SPI/QueueHw.hpp>
#include <kvasir/Net/drivers/Ch390/Ch390Registers.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace HW {
// the chip select, idle high; the bus pins are the machine's
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeOutputInitHigh(Pin::eth_cs{}));
};

struct DmaConfig {
    static constexpr auto numberOfChannels     = 2;
    static constexpr auto callbackFunctionSize = 8;   // the RX completion's generation
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

struct Ch390PioSpiConfig {
    static constexpr auto     clockSpeed   = HW::clockSpeedValue;
    static constexpr auto     pioInstance  = 0;
    static constexpr auto     smInstance   = 0;
    static constexpr unsigned cyclesPerBit = 3;   // 150 MHz / 3 = 50 MHz
    using Sck                              = Pin::eth_sck;
    using Mosi                             = Pin::eth_mosi;
    using Miso                             = Pin::eth_miso;
    // measured on the Pico 2 W's CH390 module (2026-12-20): sample lags 6, 7 and 8 of the 250 MHz wiznet image
    // all clean, so 12..24 ns - see the README
    static constexpr std::chrono::nanoseconds misoRoundTripMin{12};
    static constexpr std::chrono::nanoseconds misoRoundTripMax{24};
};
}   // namespace HW

struct SpiTiming : Kvasir::SPI::PioSpiTiming {
    static constexpr Kvasir::Bus::QueueFeatures queueFeatures{.counters
                                                              = true};   // transfers(), overruns()
};

using Spi = Kvasir::SPI::PioSpiQueued<
  HW::Ch390PioSpiConfig,
  Clock,
  HW::Dma,
  Kvasir::SPI::
    QueuedDma<HW::Dma, HW::Dma::Channel::ch0, HW::Dma::Channel::ch1, HW::Dma::Priority::high>,
  4,
  8,
  SpiTiming>;

static_assert(Spi::rateHz == 50'000'000,
              "150 MHz, three machine cycles a bit at divider 1: 50 MHz");
static_assert(
  Spi::sampleLag == 4,
  "150 MHz, a 12..24 ns round trip: bit k - 1 sampled 4 cycles (26.7 ns) after its falling edge");
static_assert(Kvasir::SPI::QueueHw<Spi::Hw>,
              "the PIO half meets the queued core's contract");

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
namespace Ch = Kvasir::Ch390;

// the CH390's typical SCK (Table 9-5, T1): the bus runs exactly that
constexpr auto spiSetup
  = Spi::setup(Kvasir::Hal::ClockMode::mode3, Kvasir::Units::hertz(50'000'000));

constexpr std::byte     chipRevision{0x2B};   // CHIPR of the H and D parts (DS 5.24)
constexpr std::uint16_t writeLen    = 1514;
constexpr std::uint16_t readLen     = 1024;
constexpr auto          readEnd     = static_cast<std::uint16_t>(Ch::receiveRingBegin + readLen);
constexpr auto          roundPeriod = 2s;
constexpr auto          replyBound  = 50ms;

std::array<std::byte, 1>        command{};
std::array<std::byte, writeLen> written{};
std::array<std::byte, readLen>  readA{};
std::array<std::byte, readLen>  readB{};
std::array<std::byte, readLen>  readC{};

Result volatile lastResult{Result::failed};
bool volatile done{};

void csLow() { apply(clear(HW::Pin::eth_cs{})); }

void csHigh() { apply(set(HW::Pin::eth_cs{})); }

constexpr Kvasir::SPI::Lines csLines{.select = &csLow, .deselect = &csHigh};

/// One request (one CS window) to its callback, turning the bus, at most replyBound.
Result run(std::byte    cmd,
           Spi::Request r) {
    command[0] = cmd;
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
        UC_LOG_W("CH390PIO|no callback within {}", replyBound);
        return Result::failed;
    }
    return lastResult;
}

bool writeRegister(Ch::Register r,
                   std::byte    v) {
    std::array<std::byte, 1> data{v};
    return run(Ch::writeCommand(r), {.tx = data}) == Result::ok;
}

/// A register's value, or nothing when the request failed.
std::optional<std::byte> readRegister(Ch::Register r) {
    std::array<std::byte, 1> data{};
    if(run(Ch::readCommand(r), {.rx = data}) != Result::ok) { return std::nullopt; }
    return data[0];
}

std::optional<std::uint16_t> readPair(Ch::Register low,
                                      Ch::Register high) {
    auto const l = readRegister(low);
    auto const h = readRegister(high);
    if(!l || !h) { return std::nullopt; }
    return static_cast<std::uint16_t>(std::to_integer<unsigned>(*h) << 8U
                                      | std::to_integer<unsigned>(*l));
}

bool setReadAddress(std::uint16_t a) {
    return writeRegister(Ch::Register::memoryReadAddressLow, static_cast<std::byte>(a & 0xFFU))
        && writeRegister(Ch::Register::memoryReadAddressHigh, static_cast<std::byte>(a >> 8U));
}

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("CH390PIO|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("CH390PIO|CHECK|{}|FAIL", what);
    }
}

void waitFor(std::chrono::microseconds t) {
    auto const until = Clock::now() + t;
    while(Clock::now() < until) {}
}

void round(std::uint8_t seed) {
    auto const overrunsBefore = Spi::overruns();

    // a software reset (NCR.RST, cleared by the chip after 10 us: DS 5.1), then the align-error count cleared (any
    // write: DS 5.34)
    writeRegister(Ch::Register::networkControl, Ch::NetworkControl::softwareReset);
    waitFor(1000us);
    writeRegister(Ch::Register::spiAlignErrorCounter, std::byte{0});

    auto const vid = readPair(Ch::Register::vendorIdLow, Ch::Register::vendorIdHigh);
    auto const pid = readPair(Ch::Register::productIdLow, Ch::Register::productIdHigh);
    auto const rev = readRegister(Ch::Register::chipRevision);
    judge(vid == Ch::vendorId && pid == Ch::productId && rev == chipRevision,
          "identity 1c00 9151 rev 2b (polled)");

    bool marOk = true;
    for(unsigned pass = 0; pass < 4; ++pass) {
        for(std::uint8_t i = 0; i < 8; ++i) {
            auto const v
              = static_cast<std::byte>(pass == 0   ? 0xFFU
                                       : pass == 1 ? 0x00U
                                       : pass == 2 ? (1U << i) ^ (i % 2 == 0 ? 0x55U : 0xAAU)
                                                   : (seed * 31U + i * 97U) & 0xFFU);
            marOk = writeRegister(Ch::offsetOf(Ch::Register::multicastHash, i), v) && marOk;
            marOk = readRegister(Ch::offsetOf(Ch::Register::multicastHash, i)) == v && marOk;
        }
    }
    judge(marOk, "the 8 MAR registers written and read back, 4 patterns (polled)");

    // the transmit memory from its start (MPTRCR.RST_TX, cleared by the chip after 1 us: DS 5.40)
    writeRegister(Ch::Register::memoryPointerControl, Ch::MemoryPointerControl::resetTransmit);
    waitFor(10us);
    for(std::size_t i = 0; i < written.size(); ++i) {
        written[i] = static_cast<std::byte>((i * 167U) ^ (i >> 3U) ^ seed);
    }
    auto const writeFrom
      = readPair(Ch::Register::memoryWriteAddressLow, Ch::Register::memoryWriteAddressHigh);
    bool const wrote
      = run(Ch::writeCommand(Ch::Register::memoryWrite), {.tx = written}) == Result::ok;
    auto const writeTo
      = readPair(Ch::Register::memoryWriteAddressLow, Ch::Register::memoryWriteAddressHigh);
    judge(wrote && writeFrom == 0 && writeTo == writeLen,
          "1514 bytes written by DMA, the write address moved by 1514");

    readA.fill(std::byte{0});
    readB.fill(std::byte{0xFF});
    readC.fill(std::byte{0x5A});
    bool const readOnce
      = setReadAddress(Ch::receiveRingBegin)
     && run(Ch::readCommand(Ch::Register::memoryRead), {.rx = readA}) == Result::ok;
    auto const readTo
      = readPair(Ch::Register::memoryReadAddressLow, Ch::Register::memoryReadAddressHigh);
    bool const readTwice
      = setReadAddress(Ch::receiveRingBegin)
     && run(Ch::readCommand(Ch::Register::memoryRead), {.rx = readB}) == Result::ok;
    bool polledOk = setReadAddress(Ch::receiveRingBegin);
    for(std::size_t a = 0; polledOk && a < readC.size(); a += 4) {
        polledOk
          = run(Ch::readCommand(Ch::Register::memoryRead), {.rx = std::span{readC}.subspan(a, 4)})
         == Result::ok;
    }
    judge(readOnce && readTo == readEnd, "1024 bytes read by DMA, the read address moved by 1024");
    judge(readTwice && readA == readB, "the same 1024 bytes read twice by DMA, alike");
    judge(polledOk && readA == readC, "the same 1024 bytes in 4-byte polled requests, alike");

    judge(readRegister(Ch::Register::spiAlignErrorCounter) == std::byte{0},
          "ALNCR 0: no CS window ended inside a byte");
    judge(Spi::overruns() == overrunsBefore, "no frame stalled in the machine");
    UC_LOG_I("CH390PIO|DONE|ok={}|fail={}|transfers {}|overruns {}",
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
      "235_ch390_pio_spi: the CH390 on PIO{} SM{}, {} Hz ({} cycles a bit), MISO sampled {} cycles "
      "after the "
      "falling edge, CS GPIO{}",
      HW::Ch390PioSpiConfig::pioInstance,
      HW::Ch390PioSpiConfig::smInstance,
      Spi::rateHz,
      Spi::cyclesPerBit,
      Spi::sampleLag,
      Kvasir::Io::pinNumber(HW::Pin::eth_cs{}));

    HW::Every<Clock> tick{roundPeriod};
    std::uint8_t     seed  = 0;
    bool             first = true;
    while(true) {
        if(first || tick.due()) {
            first = false;
            round(seed);
            seed = static_cast<std::uint8_t>(seed + 0x3B);
        }
        StackProtector::turn();
        Spi::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
