// 220_ch390_net_hello: the board on the network through a WCH CH390 - a 10/100 Ethernet
// controller on an SPI module (here: an Olimex UEXT-CH390, a CH390D) - instead of the
// board's own link. The same software TCP/IP stack as 26_net_hello, DHCP for an address,
// mDNS for a name; what `ping` and `ping kvasir-example.local` reach.
//
// What it shows
//   - Kvasir::Ch390::Ch390Raw (kvasir/Net/drivers/Ch390/Ch390Raw.hpp): the driver over the queued
//     SPI master, with one pin - the chip select. The module routes neither the chip's reset
//     nor its interrupt pin, and the driver needs neither: it resets the chip through a
//     register and polls its status
//   - a link driver chosen by the example instead of by the board: HW::NetLink (Net.hpp) is
//     what the board carries - the W5500, or the radio on a W board; this example puts its
//     own driver on the board's Ethernet-module pins (Pin::eth_*, Board::ethSpiInstance:
//     where a W5500 module sits; on a W board the same four pins beside the radio) and
//     hands that to Kvasir::Net::Node, so it builds for every board and runs wherever the module
//     is plugged in
//   - Config::spiCeiling from the bus's own rate, and SPI mode 3 asked for by the driver
//     per request - the bus is configured for it too, so no request has to switch modes
//   - the TCP receive window against the chip's receive memory, as a static_assert: what a
//     peer may have in flight has to fit the chip's 13 KiB ring (Ch390Registers.hpp)
//   - the driver's Health, walked by name (Kvasir::Net::forEachCounter): the log names every
//     counter that is not zero, so a marginal wiring shows as `spi_align_errors` or
//     `spi_overruns` instead of as a slow link
#include "Net.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Net/CounterFields.hpp>
#include <kvasir/Net/drivers/Ch390/Ch390Raw.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <string_view>

using namespace std::chrono_literals;

namespace HW {
// The one line of the module the application drives: its chip select, idle high. The SPI
// pins are the SPI driver's; the LED is LedPinConfig's.
struct Ch390PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeOutputInitHigh(Pin::eth_cs{}));
};

// The module's bus: the board's Ethernet-module pins at clk_peri / 12 (150 MHz) or / 10
// (125 MHz), mode 3. The chip takes 72 MHz (CH390 datasheet V1.8, 9.4.1) and both modes 0 and
// 3 (8.1); a module on jumper wires wants a margin, and its vendor's own firmware runs
// 10 MHz.
struct Ch390SpiConfig {
    static constexpr auto clockSpeed = clockSpeedValue;   // the PL022 counts clk_peri

    static constexpr auto instance        = Board::ethSpiInstance;
    static constexpr auto sclkPinLocation = Pin::eth_sck{};
    static constexpr auto mosiPinLocation = Pin::eth_mosi{};
    static constexpr auto misoPinLocation = Pin::eth_miso{};
    static constexpr auto baudRate        = 12'500'000;
    static constexpr auto mode            = Kvasir::Hal::ClockMode::mode3;
    static constexpr auto isrPriority     = 1;
};

// The bus pins are SCK / TX / RX of that SPI block: Board.hpp checks it for the board's own
// link only, and on a radio board the module is not that.
static_assert(PinFacts::isSpiSck<Board::ethSpiInstance>(Pin::eth_sck{})
                && PinFacts::isSpiMosi<Board::ethSpiInstance>(Pin::eth_mosi{})
                && PinFacts::isSpiMiso<Board::ethSpiInstance>(Pin::eth_miso{}),
              msg("Pin::eth_sck / eth_mosi / eth_miso (GPIO ",
                  Kvasir::Io::pinNumber(Pin::eth_sck{}),
                  ", ",
                  Kvasir::Io::pinNumber(Pin::eth_mosi{}),
                  ", ",
                  Kvasir::Io::pinNumber(Pin::eth_miso{}),
                  ") are not SCK / TX / RX of SPI",
                  Board::ethSpiInstance));
}   // namespace HW

// The queued master on the two DMA channels Net.hpp sets aside for a link's bus (Dma,
// SpiDmaConfig): this example's link is the only one in its Startup list.
using Ch390Spi = Kvasir::SPI::SPIQueued<
  HW::Ch390SpiConfig,
  Clock,
  Dma,
  Kvasir::SPI::
    QueuedDma<Dma, SpiDmaConfig::channelA, SpiDmaConfig::channelB, SpiDmaConfig::priority>,
  2,
  8>;

// The node's configuration is the one every net example has (Net.hpp: MAC, hostname, DHCP,
// sizing); what the CH390 adds is its bus's clock ceiling.
struct Ch390Cfg : NetCfg {
    static constexpr auto spiCeiling = Kvasir::Units::hertz(HW::Ch390SpiConfig::baudRate);
};

// The driver, in the Startup list for its pin claim (the chip select).
using Ch390Eth = Kvasir::Ch390::Ch390Raw<Clock, Ch390Spi, HW::Pin::eth_cs, Ch390Cfg>;

namespace {
// How often the loop reports, and the one place that length is written down.
constexpr auto statsPeriod = 10s;

// A peer may put a whole receive window in flight, and every frame of it waits in the
// chip's receive ring until the driver has read it: full frames that do not fit are
// dropped by the chip. So the window is at most the full segments the ring holds.
constexpr std::size_t segmentPayload = 1448;   // MSS 1460 less the timestamp option
constexpr std::size_t framesInRing
  = Kvasir::Ch390::receiveRingBytes / Kvasir::Ch390::fullFrameInRing;
static_assert(NetSizing::tcp.rxBytes <= framesInRing * segmentPayload,
              HW::msg("the TCP receive window (",
                      NetSizing::tcp.rxBytes,
                      " bytes) does not fit the CH390's receive ring: ",
                      framesInRing,
                      " full frames"));
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::Ch390PinConfig,
                                         HW::LedPinConfig,   // LinkLed drives Pin::led
                                         HW::Trng,           // Entropy.hpp keys the stack from it
                                         Dma,
                                         Ch390Spi,
                                         Ch390Eth>;   // for its pin claim: CS

int main() {
    HW::logBoardBanner();
    UC_LOG_I("220_ch390_net_hello: CH390 on SPI{} at {} Hz, CS GPIO{}, hostname {}",
             HW::Ch390SpiConfig::instance,
             HW::Ch390SpiConfig::baudRate,
             Kvasir::Io::pinNumber(HW::Pin::eth_cs{}),
             Ch390Cfg::hostname);

    // The node outlives main() (it holds the RX/TX rings), so: static, never destroyed.
    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Ch390Eth> node{{.hostname = Ch390Cfg::hostname},
                                                                  HW::harvestEntropy()};
    Ch390Eth&                                                eth = HW::startNode(node);

    LinkLed<Ch390Eth, Clock> led{eth};

    Kvasir::Net::ServiceGroup group{node, led};

    HW::LinkWatcher<Ch390Eth> link{};
    HW::Every<Clock>          stats{statsPeriod, Clock::now() + statsPeriod};
    bool                      chipSeen = false;

    while(true) {
        auto const tick = group.poll();
        link.onTick(tick, eth);

        // ready() is the chip configured AND its link up; the address comes later (the
        // watcher's line). Said once per link, so a pulled cable shows as a second line.
        if(eth.ready() != chipSeen) {
            chipSeen = eth.ready();
            if(chipSeen) { UC_LOG_I("ch390: configured, link up"); }
        }

        if(stats.due(tick.now)) {
            UC_LOG_I("net: ready {}, {} frames received, {} sent",
                     tick.ready,
                     static_cast<std::uint32_t>(eth.host.stats.framesReceived),
                     static_cast<std::uint32_t>(eth.host.stats.framesSent));
            // Every counter of the driver that has moved, by its name: all zero is the
            // healthy state, and which one is not says what is wrong.
            Kvasir::Net::forEachCounter(eth.health(),
                                        [](std::string_view name, std::uint32_t value) {
                                            if(value != 0) {
                                                UC_LOG_W("ch390: {} = {}", name, value);
                                            }
                                        });
        }

        Ch390Spi::turn();   // the bus: timeouts of the queued SPI master

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
