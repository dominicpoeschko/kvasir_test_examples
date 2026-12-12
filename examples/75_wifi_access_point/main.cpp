// 75_wifi_access_point: the board is the network. The radio starts as a WPA2 access point
// with a fixed address, a DHCPv4 server hands addresses to whatever joins, and a TCP echo
// on port 7 is there to talk to. pico-examples' pico_w/wifi/access_point.
//
// What it shows
//   - eth.start_ap(AccessPointConfig): the radio's other role; the driver's DHCP client is
//     off in this role and the address is the config's. An access point that does not
//     start is the end of it: no DHCP, no echo, the radio's LED blinking fast as the sign
//   - Kvasir::Net::DhcpServer<Eth::Stack> (net/DhcpServer.hpp): a lease pool for the stations, a service
//     in the group like any other; leases() for the log. The pool is checked against the
//     access point's subnet and the stack's lease table at compile time: a pool outside the
//     subnet, or one that overlaps the AP's own address, is a build error, and so is one
//     bigger than the table (which the server would otherwise clamp silently)
//   - the credentials as data in the source, because an access point's are the board's
//     own, not a network's secret (the station examples take theirs from the build)
//
//   join "kvasir-ap" (passphrase "kvasir-example"), then: nc 192.168.42.1 7
#include "Net.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Net/Address.hpp>
#include <kvasir/Net/DhcpServer.hpp>
#include <kvasir/Net/Handles.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <string_view>

using namespace std::chrono_literals;
using Kvasir::Net::operator""_subnet_mask;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::NetPinConfig,
                                         HW::Trng,
                                         Dma,
                                         Spi,
                                         Eth>;

namespace {
constexpr std::uint16_t echoPort    = 7;   // RFC 862
constexpr auto          statsPeriod = 10s;
constexpr auto          failBlink = 200ms;   // the radio's LED when the access point did not start

constexpr Eth::AccessPointConfig apConfig{.ssid       = "kvasir-ap",
                                          .passphrase = "kvasir-example",
                                          .ip         = "192.168.42.1"_ip,
                                          .subnet     = "255.255.255.0"_subnet_mask,
                                          .channel    = 6};

using Dhcp = Kvasir::Net::DhcpServer<Eth::Stack>;

constexpr Dhcp::Config dhcpPool{.poolBase = "192.168.42.100"_ip, .poolSize = 8};

// The pool has to be in the access point's subnet, end to end, usable host addresses only,
// and must not contain the access point itself; and the server's lease table has to hold
// it (the server clamps a bigger pool without a word).
constexpr std::uint32_t subnet    = Kvasir::Net::toUint32(apConfig.subnet);
constexpr std::uint32_t apIp      = Kvasir::Net::toUint32(apConfig.ip);
constexpr std::uint32_t poolFirst = Kvasir::Net::toUint32(dhcpPool.poolBase);
constexpr std::uint32_t poolLast  = poolFirst + std::uint32_t{dhcpPool.poolSize} - 1U;
static_assert(Kvasir::Net::isContiguousMask(apConfig.subnet));
static_assert((poolFirst & subnet) == (apIp & subnet),
              "the DHCP pool starts outside the AP's subnet");
static_assert((poolLast & subnet) == (apIp & subnet),
              "the DHCP pool ends outside the AP's subnet");
static_assert(Kvasir::Net::isUsableHostAddress(dhcpPool.poolBase,
                                               apConfig.subnet));
static_assert(Kvasir::Net::isUsableHostAddress(Kvasir::Net::fromUint32(poolLast),
                                               apConfig.subnet));
static_assert(apIp < poolFirst || apIp > poolLast,
              "the DHCP pool contains the AP's own address");
static_assert(std::size_t{dhcpPool.poolSize} <= NetCfg::Traits::dhcpLeases,
              HW::msg("the DHCP pool of ",
                      dhcpPool.poolSize,
                      " is bigger than the stack's lease table of ",
                      NetCfg::Traits::dhcpLeases));

template<typename Port>
class TcpEcho {
public:
    explicit TcpEcho(Port port) : port_{port} {}

    template<typename TickT>
    void service(TickT const&) {
        port_.service(
          [&](auto& conn) { bytes_ += static_cast<std::uint32_t>(Kvasir::Net::pipe(conn, conn)); },
          [&](auto& conn) {
              ++accepted_;
              UC_LOG_I("tcp: connection #{} from {}", accepted_, conn.remoteIp());
          });
    }

    [[nodiscard]] std::uint32_t accepted() const { return accepted_; }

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
    UC_LOG_I(
      "75_wifi_access_point: AP \"{}\" on channel {}, {} / {}, DHCP pool {} +{}, echo on "
      "TCP {}, statistics every {}",
      apConfig.ssid,
      apConfig.channel,
      apConfig.ip,
      apConfig.subnet,
      dhcpPool.poolBase,
      dhcpPool.poolSize,
      echoPort,
      statsPeriod);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    Eth&                                                eth = node.eth();
    // No HW::startNode(): this node joins nothing, it is the network.

    if(auto const r = eth.startAp(apConfig); !r) {
        UC_LOG_C("cannot start the access point: {}", Eth::describe(r.error()));
        // Nothing to serve: no DHCP, no echo. The radio's LED blinking fast is the sign a
        // board without a log printer gets.
        Kvasir::Net::ServiceGroup idle{node};
        HW::Every<Clock>          blink{failBlink};
        bool                      on = false;
        while(true) {
            auto const tick = idle.poll();
            if(blink.due(tick.now)) {
                on = !on;
                eth.led(on);
            }
            HW::NetLink::
              turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)
            StackProtector::turn();
            Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: degraded-boot switch-up
        }
    }

    Dhcp dhcp{eth.stack};
    dhcp.start(dhcpPool);

    TcpEcho echo{node.tcp(echoPort)};

    Kvasir::Net::ServiceGroup group{node, dhcp, echo};

    bool             wasReady = false;
    HW::Every<Clock> stats{statsPeriod, Clock::now() + statsPeriod};

    while(true) {
        auto const tick = group.poll();
        // The access point's own "ready": its fixed address is up, so the line is this
        // example's, not LinkWatcher's DHCP-shaped one.
        if(tick.ready && !wasReady) {
            UC_LOG_I("access point up: join \"{}\" and nc {} {}",
                     apConfig.ssid,
                     eth.host.ip,
                     echoPort);
            eth.led(true);
        }
        wasReady = tick.ready;

        if(stats.due(tick.now)) {
            UC_LOG_I("dhcp listening {}, echo: {} connections, {} bytes",
                     dhcp.listening(),
                     echo.accepted(),
                     echo.bytes());
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
