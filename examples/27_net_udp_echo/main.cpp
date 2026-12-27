// 27_net_udp_echo: UDP both ways. Port 9000 echoes every datagram back where it came from;
// port 4444 sends a beacon to the network's broadcast address once a second. pico-examples'
// udp_beacon, plus the echo that lets a PC test it. The echo also answers on two multicast
// groups, for 30 s at a time.
//
// What it shows
//   - a service: a class with `service(Tick const&)` that owns a UdpPort. The port opens
//     itself (and re-opens after a link loss) and hands every waiting Datagram to the
//     handler; the service never sees a socket table or a bind
//   - an answer that waits for room: UdpPort::answer hands a datagram over only while the
//     driver's staging ring takes the echo, the others wait in the socket for the next pass,
//     for a second at most. How long a burst may be: README.md
//   - the zero-copy reply: a datagram goes back out in the packet it arrived in, from the
//     address it was sent to (one sent to a group: from the board's own)
//   - sendTo(endpoint, bytes) with a SendResult that says why a send did not happen; what
//     is counted as echoed is what the stack accepted, what it did not is counted as refused.
//     A datagram answer() gave up after its second never comes here: the stack counts it
//     (udp_send_refused). The broadcast endpoint is a constexpr value, the beacon text a
//     Kvasir::Net::TextWriter, which clamps instead of overrunning
//   - multicast membership: eth.joinMulticast(group) and eth.leaveMulticast(group), for an
//     IPv4 and an IPv6 group, alternating every 30 s. A join sends the IGMPv2 / MLDv1 Report,
//     a leave the IGMPv2 Leave Group (to 224.0.0.2) or MLDv1 Done (to ff02::2); while joined, a
//     datagram to the group's port 9000 is echoed, while not the stack drops it. Joins are
//     counted: each join here has its leave, and a group a service joined too (mDNS, PTP)
//     stays joined after it
//   - ServiceGroup with three services and the LED (LinkLed, so HW::LedPinConfig is in the
//     Startup list); HW::startNode and HW::LinkWatcher for the bring-up and the log
//
//   nc -u kvasir-example.local 9000                # type, and it comes back
//   22 datagrams at once and how many come back: README.md, "Expected"
//   nc -u -l 4444                                  # the beacons (from any host on the subnet)
//   socat - UDP4-DATAGRAM:239.255.0.27:9000        # echoed while the board is in the group
#include "Net.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Net/TextWriter.hpp>
#include <kvasir/Net/UdpPort.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <span>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

namespace {
constexpr std::uint16_t echoPort         = 9000;
constexpr std::uint16_t beaconPort       = 4444;
constexpr auto          beaconPeriod     = 1s;
constexpr auto          statsPeriod      = 10s;
constexpr auto          membershipPeriod = 30s;

/// The groups the echo answers on while the board is a member: one of the IPv4 Local Scope
/// (RFC 2365 section 6.1, 239.255.0.0/16) and a transient link-local IPv6 one (RFC 4291
/// section 2.7: flags T, scope 2).
constexpr Kvasir::Net::Ipv4Address groupV4{"239.255.0.27"};
constexpr Kvasir::Net::Ipv6Address groupV6{"ff12::27"};

/// Where the beacons go: the limited broadcast address, a compile-time value.
constexpr Kvasir::Net::UdpEndpoint beaconTo{Kvasir::Net::IpAddr{"255.255.255.255"_ip}, beaconPort};
}   // namespace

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
/// Echo: every datagram back to its sender, in the packet it arrived in. The port is
/// move-only (one owner of a bound port), so it is taken by value and moved in.
template<typename Port>
class UdpEcho {
public:
    explicit UdpEcho(Port port) : port_{std::move(port)} {}

    template<typename TickT>
    void service(TickT const&) {
        port_.answer([&](auto& d) {
            // The owning path: `pkt` is the packet the datagram came in; the stripped
            // headers are the reply's headroom, so no copy happens anywhere. The size is
            // read before the packet is given away.
            auto const size = static_cast<std::uint32_t>(d.data.size());
            // reply, not sendTo(d.from): from the address the datagram was sent to, if it is ours.
            auto const result = d.pkt ? port_->reply(d, std::move(d.pkt))
                                      : port_->reply(d, std::span<std::byte const>{d.data});
            // Echoed means the stack took it; a refused send is a datagram received and
            // not answered, and is counted as such.
            if(Kvasir::Net::ok(result)) {
                ++datagrams_;
                bytes_ += size;
            } else {
                ++refused_;
            }
        });
    }

    [[nodiscard]] std::uint32_t datagrams() const { return datagrams_; }

    [[nodiscard]] std::uint32_t bytes() const { return bytes_; }

    [[nodiscard]] std::uint32_t refused() const { return refused_; }

private:
    Port          port_;
    std::uint32_t datagrams_{};
    std::uint32_t bytes_{};
    std::uint32_t refused_{};
};

template<typename Port>
UdpEcho(Port) -> UdpEcho<Port>;

/// Beacon: one line to the broadcast address per BeaconPeriod, with a counter and the uptime.
template<typename Port>
class UdpBeacon {
public:
    explicit UdpBeacon(Port port) : port_{std::move(port)} {}

    template<typename TickT>
    void service(TickT const& tick) {
        // Opens the port on the first pass and drains anything sent to it (nothing is
        // expected; a stray datagram must not sit in the queue for ever).
        port_.service([](auto&) {});
        if(!next_.due(tick.now)) { return; }
        // One beacon per period from now, not a catch-up: a service is not pumped while
        // the link is down, and the beacons missed meanwhile are not owed to anyone.
        next_.skipTo(tick.now);

        // The line, assembled in a TextWriter: text and decimal numbers into a fixed buffer
        // that clamps rather than overruns.
        Kvasir::Net::TextWriter<64> line{};
        line.put("beacon ");
        line.putUint(++count_);
        line.put(" from ");
        line.put(NetCfg::hostname);
        line.put(" uptime ");
        line.putUint(static_cast<std::uint32_t>(
          std::chrono::duration_cast<std::chrono::seconds>(tick.now.time_since_epoch()).count()));
        line.put("\n");

        auto const result = port_->sendTo(beaconTo, std::as_bytes(std::span{line.view()}));
        if(!Kvasir::Net::ok(result)) { ++refused_; }
    }

    [[nodiscard]] std::uint32_t sent() const { return count_; }

    [[nodiscard]] std::uint32_t refused() const { return refused_; }

private:
    Port             port_;
    HW::Every<Clock> next_{beaconPeriod};
    std::uint32_t    count_{};
    std::uint32_t    refused_{};
};

template<typename Port>
UdpBeacon(Port) -> UdpBeacon<Port>;

/// Multicast membership: in both groups for one MembershipPeriod, out of them for the next.
/// The echo's port needs nothing for it - the IP layer accepts a group's datagrams while it
/// is joined and the port takes them like any other.
template<typename EthT>
class GroupMembership {
public:
    explicit GroupMembership(EthT& eth) : eth_{eth} {}

    template<typename TickT>
    void service(TickT const& tick) {
        // Not before there is an IPv4 address: an IGMP message carries it as its source.
        if(!eth_.host.hasIp() || !next_.due(tick.now)) { return; }
        next_.skipTo(tick.now);
        joined_ = !joined_;
        if(joined_) {
            // False: the group table (four per family) is full.
            if(!eth_.joinMulticast(groupV4) || !eth_.joinMulticast(groupV6)) { ++refused_; }
            UC_LOG_I("udp: joined {} and {} for {}", groupV4, groupV6, membershipPeriod);
        } else {
            // False: the group was not joined. A leave undoes one join; the last one sends
            // the Leave Group / Done.
            if(!eth_.leaveMulticast(groupV4) || !eth_.leaveMulticast(groupV6)) { ++refused_; }
            UC_LOG_I("udp: left {} and {} for {}", groupV4, groupV6, membershipPeriod);
        }
    }

    [[nodiscard]] std::uint32_t refused() const { return refused_; }

private:
    EthT&            eth_;
    HW::Every<Clock> next_{membershipPeriod};
    bool             joined_{false};
    std::uint32_t    refused_{};
};
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("27_net_udp_echo: echo on UDP {}, beacon to broadcast:{} every {}",
             echoPort,
             beaconTo.port,
             beaconPeriod);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    Eth&                                                eth = HW::startNode(node);

    UdpEcho              echo{node.udp(echoPort)};
    UdpBeacon            beacon{node.udp(beaconPort)};
    GroupMembership<Eth> membership{eth};
    LinkLed<Eth, Clock>  led{eth};

    Kvasir::Net::ServiceGroup group{node, echo, beacon, membership, led};

    HW::LinkWatcher<Eth> link{};
    HW::Every<Clock>     stats{statsPeriod, Clock::now() + statsPeriod};

    while(true) {
        auto const tick = group.poll();
        link.onTick(tick, eth);

        if(stats.due(tick.now)) {
            UC_LOG_I(
              "udp: echoed {} datagrams ({} bytes, {} refused), {} beacons sent, {} refused, "
              "{} group changes refused",
              echo.datagrams(),
              echo.bytes(),
              echo.refused(),
              beacon.sent(),
              beacon.refused(),
              membership.refused());
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
