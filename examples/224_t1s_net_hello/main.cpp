// 224_t1s_net_hello: the board on a 10BASE-T1S segment through a Microchip LAN8650/1 - a
// MAC-PHY on SPI that speaks the OPEN Alliance TC6 protocol - instead of the board's own link.
// The same software TCP/IP stack as 26_net_hello, DHCP for an address, mDNS for a name; what
// `ping` and `ping kvasir-example.local` reach from a host on the segment.
//
// What it shows
//   - Kvasir::Tc6::Lan8650Raw (kvasir/Net/drivers/Tc6/Lan8650.hpp): the generic TC6 driver
//     (Tc6Raw.hpp) bound to the LAN8650/1 by its chip policy - the bring-up sequence from the
//     vendor's configuration, the chunk payload size, where the link state lives. Two pins: chip
//     select and RESET_N; the interrupt line is not needed, the driver polls the chip's status
//   - the segment's access method as configuration: NetCfg-style `tc6Link` with PLCA on, this
//     node's identifier and the segment's node count (Lan8650::PlcaConfiguration). Without the
//     member the chip runs plain CSMA/CD
//   - a link driver chosen by the example instead of by the board, on pins of its own: the
//     T1S module's six wires on GP2..GP7 (SPI0), so it builds for every board and runs wherever
//     the module is wired that way
//   - Config::spiCeiling from the bus's own rate, and SPI mode 0, as the chip clocks it
//   - the driver's Health, walked by name (Kvasir::Net::forEachCounter): the log names every
//     counter that is not zero, so a marginal wiring shows as `footer_parity` or
//     `sync_losses` instead of as a slow link
#include "Net.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Net/CounterFields.hpp>
#include <kvasir/Net/drivers/Tc6/Lan8650.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

namespace HW {
// The module's wires. SCK, SDI and SDO on SPI0's GP2 / GP3 / GP4, chip select and RESET_N as
// plain outputs; IRQ_N (GP6) stays unconnected in software. RESET_N is GP7 unless the board's own
// LED is there (the Feather pinout): then GP6, the IRQ_N wire, which the driver does not read.
namespace T1sPin {
    using sck  = Gpio<2>;   // SCLK     SPI0 SCK
    using mosi = Gpio<3>;   // SDI      SPI0 TX
    using miso = Gpio<4>;   // SDO      SPI0 RX
    using cs   = Gpio<5>;   // CS_N
    using reset
      = std::conditional_t<Kvasir::Io::pinNumber(Pin::led{}) == 7, Gpio<6>, Gpio<7>>;   // RESET_N
}   // namespace T1sPin

inline constexpr unsigned t1sSpiInstance = 0;

// The two lines the driver drives itself, both idle high: chip select, and RESET_N (low holds
// the chip in reset; the driver pulses it). The SPI pins are the SPI driver's; the LED is
// LedPinConfig's.
struct T1sPinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutputInitHigh(T1sPin::cs{}), makeOutputInitHigh(T1sPin::reset{}));
};

// The chip's bus. The LAN8650/1 takes up to 25 MHz (DS60001734, section 5 "Serial Peripheral
// Interface (SPI)") and captures on the rising edge of SCLK, changing data on the falling one
// (section 5.1 "SPI Format"): mode 0. clk_peri / 10 - 15 MHz at 150 MHz, 12.5 MHz at 125 MHz -
// leaves a margin for a module on jumper wires.
struct T1sSpiConfig {
    static constexpr auto clockSpeed = clockSpeedValue;   // the PL022 counts clk_peri

    static constexpr auto instance        = t1sSpiInstance;
    static constexpr auto sclkPinLocation = T1sPin::sck{};
    static constexpr auto mosiPinLocation = T1sPin::mosi{};
    static constexpr auto misoPinLocation = T1sPin::miso{};
    static constexpr auto baudRate        = clockSpeedValue / 10;
    static constexpr auto mode            = Kvasir::Hal::ClockMode::mode0;
    static constexpr auto isrPriority     = 1;
};

static_assert(T1sSpiConfig::baudRate <= 25'000'000,
              msg("the T1S bus at ",
                  T1sSpiConfig::baudRate,
                  " Hz is above the LAN8650/1's 25 MHz (DS60001734, section 5)"));

// The bus pins are SCK / TX / RX of that SPI block on every chip this tree builds for.
static_assert(PinFacts::isSpiSck<t1sSpiInstance>(T1sPin::sck{})
                && PinFacts::isSpiMosi<t1sSpiInstance>(T1sPin::mosi{})
                && PinFacts::isSpiMiso<t1sSpiInstance>(T1sPin::miso{}),
              msg("GPIO ",
                  Kvasir::Io::pinNumber(T1sPin::sck{}),
                  ", ",
                  Kvasir::Io::pinNumber(T1sPin::mosi{}),
                  ", ",
                  Kvasir::Io::pinNumber(T1sPin::miso{}),
                  " are not SCK / TX / RX of SPI",
                  t1sSpiInstance));
}   // namespace HW

// The queued master on the two DMA channels Net.hpp sets aside for a link's bus (Dma,
// SpiDmaConfig): this example's link is the only one in its Startup list.
using T1sSpi = Kvasir::SPI::SPIQueued<
  HW::T1sSpiConfig,
  Clock,
  Dma,
  Kvasir::SPI::
    QueuedDma<Dma, SpiDmaConfig::channelA, SpiDmaConfig::channelB, SpiDmaConfig::priority>,
  2,
  8>;

// The node's configuration is the one every net example has (Net.hpp: MAC, hostname, DHCP,
// sizing); what the T1S link adds is its bus's clock ceiling and how this node shares the
// segment.
struct T1sCfg : NetCfg {
    static constexpr auto spiCeiling = Kvasir::Units::hertz(HW::T1sSpiConfig::baudRate);

    // PLCA: every node of the segment agrees on the node count and holds an identifier of its
    // own; identifier 0 is the coordinator and sends the beacon. Here: node 2 of 3, beside two
    // USB T1S adapters as nodes 0 and 1. On another segment edit the two numbers, or drop the
    // member for CSMA/CD.
    static constexpr Kvasir::Tc6::LinkOptions tc6Link{
      .plca = {.enable = true, .nodeIdentifier = 2, .nodeCount = 3}
    };
};

// The driver, in the Startup list for its pin claims (chip select and reset).
using T1sEth = Kvasir::Tc6::Lan8650Raw<Clock, T1sSpi, HW::T1sPin::cs, HW::T1sPin::reset, T1sCfg>;

namespace {
// How often the loop reports, and the one place that length is written down.
constexpr auto statsPeriod = 10s;
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::T1sPinConfig,
                                         HW::LedPinConfig,   // LinkLed drives Pin::led
                                         HW::Trng,           // Entropy.hpp keys the stack from it
                                         Dma,
                                         T1sSpi,
                                         T1sEth>;   // for its pin claims: CS, RESET_N

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "224_t1s_net_hello: LAN8650/1 on SPI{} at {} Hz, CS GPIO{}, RESET_N GPIO{}, "
      "PLCA node {} of {}, hostname {}",
      HW::T1sSpiConfig::instance,
      HW::T1sSpiConfig::baudRate,
      Kvasir::Io::pinNumber(HW::T1sPin::cs{}),
      Kvasir::Io::pinNumber(HW::T1sPin::reset{}),
      T1sCfg::tc6Link.plca.nodeIdentifier,
      T1sCfg::tc6Link.plca.nodeCount,
      T1sCfg::hostname);

    // The node outlives main() (it holds the RX/TX rings), so: static, never destroyed.
    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<T1sEth> node{{.hostname = T1sCfg::hostname},
                                                                HW::harvestEntropy()};
    T1sEth&                                                eth = HW::startNode(node);

    LinkLed<T1sEth, Clock> led{eth};

    Kvasir::Net::ServiceGroup group{node, led};

    HW::LinkWatcher<T1sEth> link{};
    HW::Every<Clock>        stats{statsPeriod, Clock::now() + statsPeriod};
    bool                    chipReady = false;

    while(true) {
        auto const tick = group.poll();
        link.onTick(tick, eth);

        // ready() is the chip configured; the link and the address come later (the watcher's
        // line). Said once per change, so a chip that resets itself shows as a second line.
        if(eth.ready() != chipReady) {
            chipReady = eth.ready();
            if(chipReady) { UC_LOG_I("t1s: chip configured"); }
        }

        if(stats.due(tick.now)) {
            UC_LOG_I("net: ready {}, {} frames received, {} sent",
                     tick.ready,
                     static_cast<std::uint32_t>(eth.host.stats.framesReceived),
                     static_cast<std::uint32_t>(eth.host.stats.framesSent));
            // Every counter of the driver that has moved, by its name: all zero is the
            // healthy state, and which one is not says what is wrong. The accounting ones
            // (`chunks`, `exchanges`: CounterField::accounting) move on every healthy pass
            // and are left out - on the board they were four warnings every ten seconds.
            Kvasir::Net::forEachCounter(eth.health(), [](auto const& field, std::uint32_t value) {
                if(value != 0 && !field.accounting) { UC_LOG_W("t1s: {} = {}", field.name, value); }
            });
        }

        T1sSpi::turn();   // the bus: timeouts of the queued SPI master

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
