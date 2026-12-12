// 28_net_tcp_echo: a TCP server on port 7 that sends every byte back. Several connections
// at once, each served in turn from the one loop. pico-examples' tcp_server.
//
// What it shows
//   - a TCP service: `port_.service(handler)` accepts what is pending on the listening
//     port and visits every open TcpStream on it; a peer that hung up and left nothing
//     behind is closed by the port itself
//   - Kvasir::Net::pipe(in, out): the zero-copy loop that moves bytes from one stream's
//     receive queue into another's (here the same) send queue, as much as fits
//   - the connection pool: `node.tcp(port)` draws from the node's pool, sized in NetSizing
//     (four connections here); a fifth client waits in the listen backlog. Closures are
//     not counted but derived - accepted minus the port's active connections - so a
//     stream that stays visible for a pass after it closed cannot be counted twice
//   - HW::startNode, HW::LinkWatcher and LinkLed (HW::LedPinConfig) as in 26_net_hello
//
//   nc kvasir-example.local 7                # type, and it comes back
#include "Net.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Net/Handles.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <utility>

using namespace std::chrono_literals;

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
                                         Eth>;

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
    UC_LOG_I("28_net_tcp_echo: echo on TCP {}, up to {} connections, statistics every {}",
             echoPort,
             NetCfg::Traits::tcpConnections,
             statsPeriod);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    Eth&                                                eth = HW::startNode(node);

    TcpEcho             echo{node.tcp(echoPort)};
    LinkLed<Eth, Clock> led{eth};

    Kvasir::Net::ServiceGroup group{node, echo, led};

    HW::LinkWatcher<Eth> link{};
    HW::Every<Clock>     stats{statsPeriod, Clock::now() + statsPeriod};

    while(true) {
        auto const tick = group.poll();
        link.onTick(tick, eth);

        if(stats.due(tick.now)) {
            UC_LOG_I("tcp: {} connections accepted, {} closed, {} bytes echoed",
                     echo.accepted(),
                     echo.closed(),
                     echo.bytes());
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
