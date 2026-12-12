// 155_hal_vocabulary: the SDK's HAL vocabulary (Kvasir_SDK kvasir/Hal/) on a real Startup list - a UART used
// only through the Hal::Uart::ByteSource / ByteSink concepts, a clock rate read back off the clock tree, and the
// block owners and DMA channels of the list printed from its types. Judges itself: HAL|DONE|ok=..|fail=..
//
// What it shows
//   - Hal::Uart::ByteSink / ByteSource: sendAll() and receiveFor() below take any family's UART (RP, SAM SERCOM,
//     STM32) by concept; the RP UartBehavior meets both (static_assert). On the Feather a GPIO0 -> GPIO1 jumper
//     loops the frame back and it is compared byte for byte; the Pico has no jumper, so there only TX and txIdle()
//     run (the README says so)
//   - Hal::hzOf<Clocks::ClkPeri, ClockSettings::Provides>(): the rate the UART's and SPI's clock is programmed to,
//     the same number their `clockSpeed` claims (Hal::Claim)
//   - Hal::Owns<Regs>: each block's driver provides its base address (UART0, SPI0), so a second driver on one
//     block does not build; Hal::DmaChannel<controller, n>: the DmaBase provides channels 0..2, the SPI claims 0
//     and 1, the UART 2 - all of it read from the types with Startup::ResourceIds and logged
//   - Hal::ClockMode: the SPI's CPOL/CPHA in the shared enum (Hal/Spi.hpp)
#include "Board.hpp"
#include "Buses.hpp"

#include <array>
#include <chip/rp_common/UART.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Hal/Clocks.hpp>
#include <kvasir/Hal/Dma.hpp>
#include <kvasir/Hal/Owns.hpp>
#include <kvasir/Hal/Spi.hpp>
#include <kvasir/Hal/Uart.hpp>
#include <kvasir/StartUp/Resources.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// One DmaBase with three channels: the SPI moves frames on 0 and 1, the UART transmits on 2.
using Bus = HW::
  SpiStack<1'000'000, Kvasir::Hal::ClockMode::mode0, HW::Pin::spi_miso, std::ratio<1, 100>, 3>;
using Dma = Bus::Dma;
using Spi = Bus::Queued;

namespace HW {
struct UartConfig {
    static constexpr auto clockSpeed = clockSpeedValue;   // claims clk_peri at this rate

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

using Uart = Kvasir::UART::
  UartBehavior<HW::UartConfig, Clock, Dma, Dma::Channel::ch2, Dma::Priority::low, 64>;

static_assert(Kvasir::Hal::Uart::ByteSource<Uart> && Kvasir::Hal::Uart::ByteSink<Uart>,
              "the RP UART is a byte stream in the shared shape");

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Spi,
                                         Uart>;

// The Pico on the bench has no TX -> RX jumper; the Feather has one (kvasir-chip-rp notes).
#ifdef KVASIR_CHIP_RP2040
inline constexpr bool loopbackWired = false;
#else
inline constexpr bool loopbackWired = true;
#endif

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("HAL|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// ---- code that only knows the concepts ----------------------------------------------------

/// Hands `bytes` to the sink until all of it is taken, then waits until the last stop bit is out.
template<Kvasir::Hal::Uart::ByteSink S>
bool sendAll(std::span<std::byte const> bytes,
             Clock::duration            timeout) {
    auto const end = Clock::now() + timeout;
    while(!bytes.empty()) {
        bytes = bytes.subspan(S::send(bytes));
        if(Clock::now() > end) { return false; }
    }
    while(!S::txIdle()) {
        if(Clock::now() > end) { return false; }
    }
    return true;
}

/// Collects bytes into `out` until it is full or `timeout` passes; a nullopt mark counts in `marks`.
template<Kvasir::Hal::Uart::ByteSource S>
std::size_t receiveFor(std::span<std::byte> out,
                       Clock::duration      timeout,
                       std::uint32_t&       marks) {
    auto const               end = Clock::now() + timeout;
    std::size_t              n   = 0;
    std::optional<std::byte> b;
    while(n < out.size() && Clock::now() < end) {
        if(!S::receive(b)) { continue; }
        if(b) {
            out[n++] = *b;
        } else {
            ++marks;
        }
    }
    return n;
}

// ---- the list's resources, read from the types --------------------------------------------

template<typename T>
inline constexpr bool isDmaChannelTag = false;

template<typename Controller>
inline constexpr bool isDmaChannelTag<Kvasir::Hal::DmaChannelTag<Controller>> = true;

template<typename R>
void logResource(std::string_view who,
                 std::string_view how) {
    using Ids = Kvasir::Startup::ResourceIds<R>;
    if constexpr(Kvasir::Startup::isResourceOf<R, Kvasir::Hal::OwnerTag>) {
        UC_LOG_I("HAL|{}|{} block {:#010x}", who, how, static_cast<std::uint32_t>(Ids::ids[0]));
    } else if constexpr(isDmaChannelTag<typename Ids::tag>) {
        UC_LOG_I("HAL|{}|{} DMA channel {}", who, how, static_cast<std::uint32_t>(Ids::ids[0]));
    }
}

template<typename... Rs>
void logEach(std::string_view who,
             std::string_view how,
             brigand::list<Rs...>) {
    (logResource<Rs>(who, how), ...);
}

/// Owners and DMA channels an entry provides and claims (clocks, pins and lines are left out).
template<typename Entry>
void logEntry(std::string_view who) {
    if constexpr(requires { typename Entry::Provides; }) {
        logEach(who, "provides", typename Entry::Provides{});
    }
    if constexpr(requires { typename Entry::Claims; }) {
        logEach(who, "claims", typename Entry::Claims{});
    }
}

template<typename R, typename List>
inline constexpr bool listHas = false;

template<typename R, typename... Rs>
inline constexpr bool listHas<R, brigand::list<Rs...>> = (std::is_same_v<R, Rs> || ...);

using DmaRegs = Kvasir::Peripheral::DMA::Registers<>;
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "155_hal_vocabulary: Hal::Uart concepts, Hal::hzOf, Hal::Owns, Hal::DmaChannel, "
      "Hal::ClockMode");

    // the clock tree, read back (Hal/Clocks.hpp)
    constexpr auto periHz
      = Kvasir::Hal::hzOf<Kvasir::Clocks::ClkPeri, HW::ClockSettings::Provides>();
    UC_LOG_I("HAL|clk_peri {} Hz (Hal::hzOf), the UART and the SPI claim {} Hz",
             static_cast<std::uint32_t>(periHz),
             static_cast<std::uint32_t>(HW::UartConfig::clockSpeed));
    judge(periHz == HW::UartConfig::clockSpeed && periHz == Bus::SpiConfig::clockSpeed,
          "the drivers claim the rate the clock tree provides");

    // the owners and channels of the list (Hal/Owns.hpp, Hal/Dma.hpp)
    logEntry<Dma>("DmaBase");
    logEntry<Spi>("SPI");
    logEntry<Uart>("UART");
    judge(listHas<Kvasir::Hal::Owns<Uart::Regs>, Uart::Provides>
            && listHas<Kvasir::Hal::OwnsAt<
                         Kvasir::Peripheral::UART::Registers<HW::UartConfig::instance>::baseAddr>,
                       Uart::Provides>,
          "the UART owns its block by base address");
    judge(listHas<Kvasir::Hal::DmaChannel<DmaRegs, 2>, Uart::Claims>
            && listHas<Kvasir::Hal::DmaChannel<DmaRegs, 0>, Spi::Claims>
            && listHas<Kvasir::Hal::DmaChannel<DmaRegs, 1>, Spi::Claims>
            && !listHas<Kvasir::Hal::DmaChannel<DmaRegs, 2>, Spi::Claims>,
          "SPI on channels 0 and 1, UART on 2, each claimed once");
    UC_LOG_I("HAL|SPI mode {} (Hal::ClockMode)", static_cast<std::uint32_t>(Bus::SpiConfig::mode));

    // the UART only through the concepts (Hal/Uart.hpp)
    static constexpr std::array<std::byte, 8> frame{std::byte{'H'},
                                                    std::byte{'A'},
                                                    std::byte{'L'},
                                                    std::byte{'-'},
                                                    std::byte{'1'},
                                                    std::byte{'5'},
                                                    std::byte{'5'},
                                                    std::byte{0xA5}};
    // what an earlier image or the boot left in the receive queue
    std::uint32_t             staleMarks = 0;
    std::array<std::byte, 64> stale{};
    static_cast<void>(receiveFor<Uart>(stale, 1ms, staleMarks));

    bool const sent = sendAll<Uart>(frame, 10ms);
    judge(sent && Uart::txIdle(),
          "ByteSink: the frame taken, txIdle() once the last stop bit is out");
    if constexpr(loopbackWired) {
        std::array<std::byte, frame.size()> back{};
        std::uint32_t                       marks = 0;
        auto const                          n     = receiveFor<Uart>(back, 10ms, marks);
        UC_LOG_I("HAL|loopback: {} of {} bytes back, {} marks", n, frame.size(), marks);
        judge(n == frame.size() && back == frame && marks == 0,
              "ByteSource: the frame back over the TX -> RX jumper, byte for byte");
    } else {
        UC_LOG_I("HAL|loopback: not wired on this board, TX and txIdle() only");
    }
    judge(Uart::send(std::span<std::byte const>{}) == 0 && Uart::txIdle(),
          "an empty send takes nothing");

    UC_LOG_I("HAL|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
