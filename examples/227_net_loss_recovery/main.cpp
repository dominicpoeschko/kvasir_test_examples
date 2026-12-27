// 227_net_loss_recovery: the TCP echo of 28_net_tcp_echo on a stack with every part of loss recovery switched on,
// and what each of them did. A connection that loses frames - a radio link, a busy network - is where it shows.
//
// What it shows
//   - NetSizing::features: TcpFeatures{.lossProbe, .proportionalRate, .forwardRto, .duplicateSack}; each is off by
//     default, needs `sack` and costs nothing while it is off (docs/Net/Tcp.md of kvasir_devices)
//   - a node configuration of the example's own beside the shared one (Net.hpp): `struct Cfg : NetCfg` with its own
//     Traits, and the link driver of that
//   - the counters that say what happened (`eth.host.stats`): timeouts and what was repaired behind them in slow
//     start, loss probes, needless timeouts and recoveries taken back, duplicates reported and heard of
//
//   nc kvasir-example.local 7 < bigfile > /dev/null
#include "Net.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Net/Handles.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <utility>

using namespace std::chrono_literals;

struct RecoverySizing : NetSizing {
    static constexpr Kvasir::Net::TcpFeatures features{.lossProbe        = true,
                                                       .proportionalRate = true,
                                                       .forwardRto       = true,
                                                       .duplicateSack    = true};
};

struct RecoveryCfg : NetCfg {
    using Traits = Kvasir::Net::ResolvedTraits<RecoverySizing>;
};

using RecoveringEth = HW::NetLink::Eth<RecoveryCfg>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::NetPinConfig,
                                         HW::LedPinConfig,   // LinkLed drives Pin::led
                                         HW::Trng,           // Entropy.hpp keys the stack from it
                                         Dma,
                                         Spi,
                                         RecoveringEth>;

namespace {
constexpr std::uint16_t echoPort    = 7;   // RFC 862
constexpr auto          statsPeriod = 10s;

template<typename Port>
class TcpEcho {
public:
    explicit TcpEcho(Port port) : port_{std::move(port)} {}

    template<typename TickT>
    void service(TickT const&) {
        port_.service(
          // Every open connection on the port, once per pass.
          [&](auto& conn) { bytes_ += static_cast<std::uint32_t>(Kvasir::Net::pipe(conn, conn)); },
          // A new connection, at the moment it is accepted.
          [&](auto& conn) {
              ++accepted_;
              UC_LOG_I("tcp: connection #{} from {} port {}",
                       accepted_,
                       conn.remoteIp(),
                       conn.remotePort());
          });
    }

    [[nodiscard]] std::uint32_t accepted() const { return accepted_; }

    /// Every connection that was accepted and is no longer on the port. Derived, not
    /// counted: the port releases a closed stream after the pass that saw it closed, so
    /// a visit-side count would depend on how many passes that takes.
    [[nodiscard]] std::uint32_t closed() const {
        return accepted_ - static_cast<std::uint32_t>(port_.active());
    }

    [[nodiscard]] std::uint32_t bytes() const { return bytes_; }

private:
    Port          port_;
    std::uint32_t accepted_{};
    std::uint32_t bytes_{};
};

template<typename Port>
TcpEcho(Port) -> TcpEcho<Port>;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("227_net_loss_recovery: echo on TCP {}, up to {} connections, statistics every {}",
             echoPort,
             RecoveryCfg::Traits::tcpConnections,
             statsPeriod);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<RecoveringEth> node{
      {.hostname = NetCfg::hostname},
      HW::harvestEntropy()};
    RecoveringEth& eth = HW::startNode(node);

    TcpEcho                       echo{node.tcp(echoPort)};
    LinkLed<RecoveringEth, Clock> led{eth};

    Kvasir::Net::ServiceGroup group{node, echo, led};

    HW::LinkWatcher<RecoveringEth> link{};
    HW::Every<Clock>               stats{statsPeriod, Clock::now() + statsPeriod};

    while(true) {
        auto const tick = group.poll();
        link.onTick(tick, eth);

        if(stats.due(tick.now)) {
            auto const& counters = eth.host.stats;
            UC_LOG_I(
              "tcp: {} connections accepted, {} bytes echoed, {} timeouts, {} repairs behind them",
              echo.accepted(),
              echo.bytes(),
              counters.tcpRetransmitTimeouts,
              counters.tcpTimeoutRepairs);
            UC_LOG_I("tcp: {} loss probes, {} recoveries, taken back: {} timeouts, {} recoveries",
                     counters.tcpLossProbes,
                     counters.tcpFastRetransmits,
                     counters.tcpSpuriousTimeouts,
                     counters.tcpSpuriousRecoveries);
            UC_LOG_I("tcp: duplicates: {} reported to peers, {} heard of from them",
                     counters.tcpDuplicatesReported,
                     counters.tcpDuplicatesHeardOf);
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
