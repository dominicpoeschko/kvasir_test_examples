// 76_wifi_roam: the radio on a network of several access points. The CYW43439's firmware
// roams by itself - it picks another access point of the same network when that looks
// better - and the driver follows: when a roam is complete the station says who it is
// again and asks whether its lease still stands. This example joins the network and counts.
//
// What it shows
//   - a roam is not a link that went down: no `link down`, Tick::linkChanged does not fire,
//     addresses and connections stay. The driver reads the chip's events about it
//     (kvasir/Net/drivers/Cyw43/Cyw43Roam.hpp) and reports through its Health table:
//     eth.health().roams, .roamFailures
//   - what the stack does then, NetStack::attachmentChanged: an ARP announcement, a
//     neighbour advertisement for every address, every multicast group reported again, the
//     DHCP lease renewed, the routers asked - counted as attachment_changes
//     (eth.host.stats.attachmentChanges), and the announcement once more two seconds later
//   - why: bridges and access points forward to where they last HEARD a station. Without
//     the announcement a station that roams while it has nothing to say is unreachable
//     until it happens to send a frame
//   - the driver's own lines for each roam, at debug level: "cyw43: roam begins",
//     "cyw43: reassociated with <address>", "cyw43: roamed to <address> - announcing"
//   - a station nobody answers: an association can bring the station every frame addressed
//     to it and no broadcast - and broadcast is how a DHCP client without an address gets
//     its replies. When the client has asked for Traits::dhcpSilence (30 s) and no reply
//     came, the driver joins the network again (eth.health().dhcpSilenceRejoins, "cyw43:
//     associated and no DHCP reply - joining again") and the client asks on the new
//     association at once. An access point that still holds the association of a station
//     which reset without leaving does this to the station that comes back
#include "Net.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>

using namespace std::chrono_literals;

namespace {
// How often the loop reports where it stands.
constexpr auto statsPeriod = 30s;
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

int main() {
    HW::logBoardBanner();
    UC_LOG_I("76_wifi_roam: a station that follows its radio from access point to access point");

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    Eth&                                                eth = HW::startNode(node);

    LinkLed<Eth, Clock> led{eth};

    Kvasir::Net::ServiceGroup group{node, led};

    HW::LinkWatcher<Eth> link{};
    HW::Every<Clock>     stats{statsPeriod, Clock::now() + statsPeriod};
    std::uint32_t        roamsSeen   = 0;
    std::uint32_t        rejoinsSeen = 0;

    while(true) {
        auto const tick = group.poll();
        link.onTick(tick, eth);

        // A roam, as the driver counts it once the station is with its new access point and
        // has said so. The link was up all the time: tick.ready did not change.
        auto const health = eth.health();
        if(health.roams != roamsSeen) {
            roamsSeen = health.roams;
            UC_LOG_I(
              "roam {}: the station moved and announced itself again ({} announcement(s) so far)",
              roamsSeen,
              static_cast<std::uint32_t>(eth.host.stats.attachmentChanges));
        }

        // The station was associated and its DHCP client got no reply for the window: the
        // driver joined again by itself.
        if(health.dhcpSilenceRejoins != rejoinsSeen) {
            rejoinsSeen = health.dhcpSilenceRejoins;
            UC_LOG_I("no DHCP reply on this association: the station joined its network again ({})",
                     rejoinsSeen);
        }

        if(stats.due(tick.now)) {
            UC_LOG_I(
              "net: ready {}, {} roam(s), {} failed attempt(s), {} link loss(es), {} join(s) "
              "for want of a DHCP reply",
              tick.ready,
              health.roams,
              health.roamFailures,
              health.linkLosses,
              health.dhcpSilenceRejoins);
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
