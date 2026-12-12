// 59_net_iperf: the board as an iperf2 server. `iperf -c <board>` measures TCP throughput
// into it, `iperf -c <board> -u -b 20M` UDP throughput with loss, reordering and jitter
// reported back to the client the way an iperf server does. Once a second the log shows
// what arrived. pico-examples' pico_w/wifi/iperf (over the W5500 here).
//
// What it shows
//   - Kvasir::Net::iperf::TcpServer and Kvasir::Net::iperf::UdpServer (net/Iperf.hpp): two services on
//     port 5001, listed in the ServiceGroup like any other; the UDP one answers the
//     client's last datagram with iperf's server_hdr_v1 report
//   - take_interval(): the bytes since the last call, for an interval line
//   - what the stack does under load: NetSizing's TCP window and packet pool are the knobs
//     (common/Net.hpp), and the numbers here are what the W5500 over SPI at clk/8 delivers
//   - the net example's frame (common/Net.hpp): the Node keyed from HW::harvestEntropy(),
//     HW::startNode() brings the link up, HW::LinkWatcher logs the addresses once on the
//     rising edge - here with the command line to run - and HW::Every paces the interval
//     line
//
//   iperf -c kvasir-example.local -t 10 -i 1
//   iperf -c kvasir-example.local -u -b 10M -t 10 -i 1
#include "Net.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Net/Iperf.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>

using namespace std::chrono_literals;

namespace {
// The interval line's length, and the rate it implies: bytes over that interval as kbit/s,
// computed once from the interval rather than as `* 8 / 1000` next to every log call.
constexpr auto intervalValue = 1s;

constexpr std::uint64_t kbitPerSecond(std::uint64_t bytes) {
    constexpr auto seconds
      = std::chrono::duration_cast<std::chrono::seconds>(intervalValue).count();
    static_assert(seconds > 0, "the interval must be whole seconds");
    return bytes * 8 / 1000 / static_cast<std::uint64_t>(seconds);
}

static_assert(kbitPerSecond(125'000) == 1000);
}   // namespace

// LinkLed drives Pin::led on a W5500 board: HW::LedPinConfig makes it an output (NetPinConfig
// owns the link's pins only).
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::NetPinConfig,
                                         HW::LedPinConfig,
                                         HW::Trng,   // Entropy.hpp keys the stack from it
                                         Dma,
                                         Spi,
                                         Eth>;

int main() {
    HW::logBoardBanner();
    UC_LOG_I("59_net_iperf: iperf2 server on TCP and UDP {}", Kvasir::Net::iperf::defaultPort);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    Eth&                                                eth = HW::startNode(node);

    Kvasir::Net::iperf::TcpServer tcp{node.tcp(Kvasir::Net::iperf::defaultPort)};
    Kvasir::Net::iperf::UdpServer udp{node.udp(Kvasir::Net::iperf::defaultPort)};
    LinkLed<Eth, Clock>           led{eth};

    Kvasir::Net::ServiceGroup group{node, tcp, udp, led};

    HW::LinkWatcher<Eth> link{};
    HW::Every<Clock>     interval{intervalValue, Clock::now() + intervalValue};

    while(true) {
        auto const tick = group.poll();
        if(link.onTick(tick, eth)) {
            UC_LOG_I("run: iperf -c {}.local -t 10 -i 1   (or -u -b 10M for UDP)",
                     NetCfg::hostname);
        }

        if(interval.due(tick.now)) {
            auto const tcpBytes = tcp.takeInterval();
            auto const udpBytes = udp.takeInterval();
            if(tcpBytes != 0) {
                UC_LOG_I("tcp: {} bytes in {} = {} kbit/s",
                         tcpBytes,
                         intervalValue,
                         kbitPerSecond(tcpBytes));
            }
            if(udpBytes != 0) {
                auto const totals = udp.totals();
                UC_LOG_I("udp: {} bytes in {} = {} kbit/s ({} lost, {} out of order so far)",
                         udpBytes,
                         intervalValue,
                         kbitPerSecond(udpBytes),
                         totals.lost,
                         totals.outOfOrder);
            }
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
