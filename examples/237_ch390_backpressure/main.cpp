// 237_ch390_backpressure: a link that is slower than its cable, in both directions. The CH390 module of
// 220_ch390_net_hello takes 100 Mbit/s from the wire and hands it over at 12.5 on the SPI bus: what arrives faster has
// to be held back at its sender, and what the board sends faster has to wait without blocking everything else.
//
// What it shows
//   - in: DriverTraits::pauseFrames (on by default, written out here). When the chip's receive memory runs short - less
//     than 4 KiB of its 13 free, the driver's FCTR threshold - the chip itself sends an Ethernet pause frame and the
//     partner's port stops; above 8 KiB free it goes on (CH390 datasheet V1.8, 5.10 and 5.11). TCP needs that least,
//     its window already fits the ring; UDP has no window, and this is all that holds a flood of it back
//   - out: ServiceSizing::txStagingReserve. Frames wait for the bus in the driver's staging ring; TCP's new data leaves
//     the ring's last frames free, so that an acknowledgement or the answer to a ping still finds room while downloads
//     keep the ring full. Data that finds none stays in its connection's send queue: nothing is dropped
//   - a driver's traits, derived from its defaults with the one line that is this example's (`Flow`)
//   - the counters of both: receive overflows and refused frames from the driver's Health, `tcpSendBackpressure` and
//     `icmpEchoRepliesUnsent` from the stack's
//
// Set `pausesOn` to false, or `keptFrames` to 0, and build again to see the same traffic without.
//
//   iperf -c kvasir-example.local -u -b 90M -t 10          # in: a flood, its loss in the report at the end
//   for i in 1 2 3 4; do timeout 20 cat < /dev/tcp/kvasir-example.local/19 > /dev/null & done   # out (bash): downloads
//   ping -i 0.2 -c 75 kvasir-example.local                 # ... and what still gets through beside them
#include "Net.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Net/Handles.hpp>
#include <kvasir/Net/Iperf.hpp>
#include <kvasir/Net/drivers/Ch390/Ch390Raw.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <utility>

using namespace std::chrono_literals;

namespace {
// The chip pauses its partner when its receive memory runs short.
constexpr bool pausesOn = true;
// Frames that may wait for the bus, and how many of these places TCP's new data leaves free.
constexpr std::size_t stagedFrames = 6;
constexpr std::size_t keptFrames   = 2;

constexpr std::uint16_t sourcePort  = 19;   // RFC 864, the character generator
constexpr auto          statsPeriod = 5s;
}   // namespace

namespace HW {
// The module on the board's Ethernet-module pins and its bus, as in 220_ch390_net_hello.
struct Ch390PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeOutputInitHigh(Pin::eth_cs{}));
};

struct Ch390SpiConfig {
    static constexpr auto clockSpeed = clockSpeedValue;

    static constexpr auto instance        = Board::ethSpiInstance;
    static constexpr auto sclkPinLocation = Pin::eth_sck{};
    static constexpr auto mosiPinLocation = Pin::eth_mosi{};
    static constexpr auto misoPinLocation = Pin::eth_miso{};
    static constexpr auto baudRate        = 12'500'000;
    static constexpr auto mode            = Kvasir::Hal::ClockMode::mode3;
    static constexpr auto isrPriority     = 1;
};
}   // namespace HW

using Ch390Spi = Kvasir::SPI::SPIQueued<
  HW::Ch390SpiConfig,
  Clock,
  Dma,
  Kvasir::SPI::
    QueuedDma<Dma, SpiDmaConfig::channelA, SpiDmaConfig::channelB, SpiDmaConfig::priority>,
  2,
  8>;

// The chip's half: what differs from the driver's defaults, and nothing else.
struct Flow : Kvasir::Ch390::DefaultTraits {
    static constexpr bool pauseFrames = pausesOn;
};

// The stack's half. A send queue of 8 KiB holds five full segments, so one download seldom fills the ring by itself;
// four together always have more to send than it holds.
struct BackpressureSizing : NetSizing {
    static constexpr Kvasir::Net::TcpSizing     tcp{.connections = 4,
                                                    .listeners   = 2,
                                                    .rxBytes     = 2048,
                                                    .txBytes     = 8192};
    static constexpr Kvasir::Net::ServiceSizing services{.txStagingFrames  = stagedFrames,
                                                         .txStagingReserve = keptFrames};
};

struct BackpressureCfg : NetCfg {
    using Traits = Kvasir::Net::ResolvedTraits<BackpressureSizing>;

    static constexpr auto spiCeiling = Kvasir::Units::hertz(HW::Ch390SpiConfig::baudRate);
};

static_assert(
  BackpressureSizing::tcp.connections
      * (BackpressureSizing::tcp.txBytes / BackpressureCfg::Traits::tcpMss)
    > stagedFrames,
  "the send queues together hold no more than the staging ring: it would never be full");

using Ch390Eth = Kvasir::Ch390::Ch390Raw<Clock, Ch390Spi, HW::Pin::eth_cs, BackpressureCfg, Flow>;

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

namespace {
/// Sends to every connection on its port for as long as it is open, as much as fits: the send queue is always full,
/// which is what puts the staging ring under load.
template<typename Port>
class EndlessSource {
public:
    explicit EndlessSource(Port port) : port_{std::move(port)} {}

    template<typename TickT>
    void service(TickT const&) {
        port_.service([&](auto& conn) {
            while(auto in = conn.receiveView()) {}   // RFC 864: what the peer sends is thrown away
            while(auto out = conn.sendView()) {
                auto const room = out.bytes();
                std::ranges::fill(room, std::byte{'.'});
                bytes_ += room.size();
                out.commit(room.size());
            }
        });
    }

    /// Bytes queued since the last call.
    [[nodiscard]] std::uint32_t takeInterval() { return std::exchange(bytes_, 0U); }

private:
    Port          port_;
    std::uint32_t bytes_{};
};

template<typename Port>
EndlessSource(Port) -> EndlessSource<Port>;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("237_ch390_backpressure: CH390 at {} Hz, pause frames {}, {} of {} staged frames kept",
             HW::Ch390SpiConfig::baudRate,
             Ch390Eth::pauseFrames,
             BackpressureCfg::Traits::txStagingReserve,
             BackpressureCfg::Traits::txStagingFrames);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Ch390Eth> node{{.hostname = NetCfg::hostname},
                                                                  HW::harvestEntropy()};
    Ch390Eth&                                                eth = HW::startNode(node);

    Kvasir::Net::iperf::UdpServer sink{node.udp(Kvasir::Net::iperf::defaultPort)};
    EndlessSource                 source{node.tcp(sourcePort)};
    LinkLed<Ch390Eth, Clock>      led{eth};

    Kvasir::Net::ServiceGroup group{node, sink, source, led};

    HW::LinkWatcher<Ch390Eth> link{};
    HW::Every<Clock>          stats{statsPeriod, Clock::now() + statsPeriod};

    while(true) {
        auto const tick = group.poll();
        link.onTick(tick, eth);

        if(stats.due(tick.now)) {
            auto const  health   = eth.health();
            auto const& counters = eth.host.stats;
            // iperf's loss is known when a run ends; the chip's own count of dropped frames is a floor (Health).
            UC_LOG_I(
              "in: {} bytes of UDP in {}, {} lost in the runs that ended, {} receive overflows, "
              "at least {} frames dropped",
              sink.takeInterval(),
              statsPeriod,
              sink.totals().lost,
              health.rxOverflows,
              health.rxOverflowFrames);
            UC_LOG_I(
              "out: {} bytes of TCP in {}, new data waited {} times, {} frames refused, {} pings "
              "unanswered",
              source.takeInterval(),
              statsPeriod,
              counters.tcpSendBackpressure,
              health.stageDrops,
              counters.icmpEchoRepliesUnsent);
        }

        Ch390Spi::turn();   // the bus: timeouts of the queued SPI master

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
