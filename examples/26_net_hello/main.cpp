// 26_net_hello: the board on the network. A W5500 Ethernet module, the software TCP/IP
// stack, DHCP for an address, mDNS for a name, SNTP for the time. Nothing is served yet:
// this is the bring-up every other net_* example starts from, and what `ping` and
// `ping kvasir-example.local` reach.
//
// What it shows
//   - common/Net.hpp: the SPI bus the W5500 hangs on, the stack's sizing (NetSizing), the
//     node's configuration (NetCfg: MAC, hostname, DHCP) and the link driver type `Eth`
//   - Kvasir::Net::Node<Eth>: the driver, the TCP connection pool and the host services
//     (mDNS, DNS, SNTP, PTP) as one object with the boot sequence done once
//   - the stack's 128-bit key as the Node's constructor argument: HW::harvestEntropy()
//     (Entropy.hpp, the one thing the stack cannot do for itself) from the TRNG, through
//     Kvasir::Net::EntropyPool; no node, driver or stack exists without one
//   - HW::startNode(node): what every net example does once the node exists - bring the
//     link up (joining the network on a radio board)
//   - Kvasir::Net::ServiceGroup: the one list a main loop pumps; `group.poll()` runs the
//     driver, the stack and the host services and hands back a Tick {now, ready,
//     link_changed}
//   - HW::LinkWatcher: the addresses in the log once the link is up, a warning when it
//     goes; the link on the LED (LinkLed, which is why HW::LedPinConfig is in the Startup
//     list next to NetPinConfig); the SNTP sample in the log once
//   - one source for both boards: HW::Board::Wifi says whether the link is the radio or the
//     W5500, and the banner keys on it with `if constexpr` rather than the preprocessor
#include "Net.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>

using namespace std::chrono_literals;

namespace {
// How often the loop reports, and the one place that length is written down.
constexpr auto statsPeriod = 10s;

// The banner: which link this board has and what bus it hangs on. HW::Board::Wifi is the
// compile-time fact Net.hpp picks the driver by, so the line is chosen by `if constexpr`
// on it; the W5500 line names the SPI block, which the radio's PIO bus does not have, so
// the link is a template parameter and the other board's line is never instantiated.
template<typename Link = HW::NetLink>
void logBanner() {
    if constexpr(HW::Board::wifi) {
        UC_LOG_I("26_net_hello: {} on PIO SPI at {} Hz, hostname {}",
                 Link::name,
                 Link::SpiConfig::baudRate,
                 NetCfg::hostname);
    } else {
        UC_LOG_I("26_net_hello: {} on SPI{} at {} Hz, hostname {}",
                 Link::name,
                 Link::SpiConfig::instance,
                 Link::SpiConfig::baudRate,
                 NetCfg::hostname);
    }
}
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
                                         Eth>;   // for its pin claims: CS and RST

int main() {
    HW::logBoardBanner();
    logBanner();

    // The node outlives main() (it holds the RX/TX rings), so: static, never destroyed.
    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    Eth&                                                eth = HW::startNode(node);

    LinkLed<Eth, Clock> led{eth};

    // The one list. Members are pumped in this order once the link is ready; a member that
    // says `pump = Pump::always` (the LED) runs regardless.
    Kvasir::Net::ServiceGroup group{node, led};

    HW::LinkWatcher<Eth> link{};
    HW::Every<Clock>     stats{statsPeriod, Clock::now() + statsPeriod};
    bool                 timeLogged = false;
    std::uint32_t        turns      = 0;

    while(true) {
        ++turns;
        auto const tick = group.poll();
        link.onTick(tick, eth);

        // The host services resolve the time server once a resolver is known and query it;
        // the first sample says where the board's boot-relative clock stands against the
        // world's. The offset is RFC 4330's: what to add to our clock to get Unix time, so
        // on a clock that started at boot it is the Unix epoch itself, give or take the
        // uptime; the round trip is the sample's figure of merit.
        if(tick.ready && !timeLogged) {
            if(auto const sample = node.host().sntp().last()) {
                timeLogged = true;
                // The sample's times carry their unit, so the log line does not have to
                // name it.
                UC_LOG_I(
                  "sntp: unix time {}, unix epoch offset of our clock {} (stratum {}), "
                  "round trip {}",
                  sample->serverTime,
                  sample->offset,
                  sample->stratum,
                  sample->roundTrip);
            }
        }

        if(stats.due(tick.now)) {
            UC_LOG_I("net: ready {}, {} loop turns in {}", tick.ready, turns, statsPeriod);
            turns = 0;
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
