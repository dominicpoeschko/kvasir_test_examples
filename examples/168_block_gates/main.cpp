// 168_block_gates: the block-gate check (Kvasir_SDK kvasir/Hal/Block.hpp) over the RP chips' block tables
// (chip/Blocks.hpp, chip/rp_common/Block.hpp). Judges itself: GATES|DONE|ok=..|fail=..
//
// What it shows
//   - Rp::Block<Regs>: a driver's per-instance facts as one table row - the RESET and RESET_DONE fields, the gate id
//     (the RESET bit), the interrupt lines and the DMA requests - read here for the listed UART and SPI and checked
//     against what the drivers use (their powerClockEnable, InterruptIndexs, Tx/RxDmaTrigger)
//   - the gate check itself, at compile time: an entry that writes the UART block with no listed opener is Startup's
//     "a peripheral writes a block that no listed powerClockEnable opens" (a static_assert below proves the derived
//     claim, the README quotes the error); the same writes after a clear(reset) pass. On the RP2040 the check is new
//   - at run time: RESET_DONE of the listed blocks is set after Startup, while the PWM, which no entry lists, is still
//     held in reset by FirstInitStep
#include "Board.hpp"
#include "Buses.hpp"

#include <bit>
#include <chip/Blocks.hpp>
#include <chip/rp_common/UART.hpp>
#include <cstdint>
#include <kvasir/Hal/Block.hpp>
#include <kvasir/StartUp/Resources.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <peripherals/PWM.hpp>
#include <peripherals/SPI.hpp>
#include <ratio>
#include <string_view>
#include <type_traits>

using Clock = HW::SystickClock;

// One DmaBase with three channels: the SPI on 0 and 1, the UART on 2.
using Bus = HW::
  SpiStack<1'000'000, Kvasir::Hal::ClockMode::mode0, HW::Pin::spi_miso, std::ratio<1, 100>, 3>;
using Dma = Bus::Dma;
using Spi = Bus::Queued;

namespace HW {
struct UartConfig {
    static constexpr auto clockSpeed    = clockSpeedValue;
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

using UartRegs = Kvasir::Peripheral::UART::Registers<HW::Board::uartInstance>;
using SpiRegs  = Kvasir::Peripheral::SPI::Registers<HW::Board::spiInstance>;
using PwmRegs  = Kvasir::Peripheral::PWM::Registers<>;
using UartRow  = Kvasir::Rp::Block<UartRegs>;
using SpiRow   = Kvasir::Rp::Block<SpiRegs>;
using PwmRow   = Kvasir::Rp::Block<PwmRegs>;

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

// ---- the check, at compile time -------------------------------------------------------------------------------
namespace {
template<typename... Ts>
using tlist = brigand::list<Ts...>;
using Kvasir::Startup::ResourceCheck;

// A UART register write in a later phase claims the UART's gate (the RESET bit) ...
using UartWrite = decltype(set(UartRegs::UARTCR::uarten));
static_assert(std::is_same_v<Kvasir::Startup::ClaimOfAction<UartWrite>::type,
                             tlist<Kvasir::Hal::Gate<UartRow::id>>>);
// ... and the reset release in a powerClockEnable provides it.
static_assert(
  std::is_same_v<Kvasir::Startup::ResourceOfAction<decltype(clear(UartRow::reset))>::type,
                 tlist<Kvasir::Hal::Gate<UartRow::id>>>);

struct
  WritesWithoutOpener {   // what the check refuses: "a peripheral writes a block that no listed ... opens"
    static constexpr auto initStepPeripheryConfig
      = Kvasir::MPL::list(set(UartRegs::UARTCR::uarten));
};

struct WritesAfterOpener {
    static constexpr auto powerClockEnable = Kvasir::MPL::list(clear(UartRow::reset));
    static constexpr auto initStepPeripheryConfig
      = Kvasir::MPL::list(set(UartRegs::UARTCR::uarten));
};

static_assert(!ResourceCheck<tlist<WritesWithoutOpener>>::claimsProvided);
static_assert(ResourceCheck<tlist<WritesAfterOpener>>::value);

// The drivers take their facts from the same rows.
using UartBase = Kvasir::UART::UartBase<HW::UartConfig>;
static_assert(std::is_same_v<std::remove_cvref_t<decltype(UartBase::powerClockEnable)>,
                             std::remove_cvref_t<decltype(WritesAfterOpener::powerClockEnable)>>);
static_assert(std::is_same_v<UartBase::InterruptIndexs,
                             UartRow::Irqs>);
static_assert(UartBase::txDmaTrigger == UartRow::dreqTx
              && UartBase::rxDmaTrigger == UartRow::dreqRx);

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("GATES|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

template<typename Row>
bool resetDone() {
    return get<0>(apply(read(Row::resetDone))) != 0;
}

template<typename Row,
         typename Regs>
void logRow(std::string_view name) {
    UC_LOG_I("GATES|{} at {:#010x}: gate id {}, tx DREQ {}, rx DREQ {}, out of reset: {}",
             name,
             static_cast<std::uint32_t>(Regs::baseAddr),
             static_cast<std::uint32_t>(Row::id),
             static_cast<std::uint32_t>(Row::dreqTx),
             static_cast<std::uint32_t>(Row::dreqRx),
             std::string_view{resetDone<Row>() ? "yes" : "no"});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "168_block_gates: Rp::Block rows, the gate check, RESET_DONE of listed and unlisted blocks");

    logRow<UartRow, UartRegs>("UART");
    logRow<SpiRow, SpiRegs>("SPI");
    logRow<PwmRow, PwmRegs>("PWM");

    judge(resetDone<UartRow>() && resetDone<SpiRow>(), "the listed UART and SPI are out of reset");
    judge(!resetDone<PwmRow>(), "the PWM, which no entry lists, is still held in reset");
    judge(UartRow::id
            == static_cast<unsigned>(
              std::countr_zero(std::remove_cvref_t<decltype(UartRow::reset)>::mask)),
          "the UART's gate id is its RESET bit");

    UC_LOG_I("GATES|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
