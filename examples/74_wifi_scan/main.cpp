// 74_wifi_scan: every ten seconds the radio sweeps the channels and the networks it heard
// are logged, strongest first: name, signal, channel, security. No network is joined.
// pico-examples' pico_w/wifi/wifi_scan.
//
// What it shows
//   - eth.start_scan() / scanning() / scan_results() (kvasir/Net/drivers/Cyw43/Cyw43Raw.hpp): a
//     scan is asynchronous; the results table fills as the escan events arrive and is
//     ordered by signal strength; scan_heard() and scan_hidden() count what did not make
//     the table (duplicates, hidden SSIDs)
//   - Kvasir::CYW43::describe(Security): open / WEP / WPA / WPA2 from the beacon's IEs
//   - the radio without a station: it listens, and nothing on the network sees it; the
//     radio's own LED is on while a sweep runs, the external Pin::led is not touched
#include "Net.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <string_view>

using namespace std::chrono_literals;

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
constexpr auto scanPeriod = 10s;
constexpr auto firstScan  = 2s;   // after boot: the firmware is still loading before that
constexpr auto retryAfter = 1s;   // when the radio was not ready for a scan
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("74_wifi_scan: a scan every {}", scanPeriod);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    Eth&                                                eth = node.eth();
    // No HW::startNode(): nothing is joined, the radio only listens.

    Kvasir::Net::ServiceGroup group{node};

    // Not an HW::Every: the next scan is one of two distances from *now* (RetryAfter while
    // the firmware loads, ScanPeriod after a sweep started), never a schedule to catch up on.
    auto          nextScan   = Clock::now() + firstScan;
    std::uint32_t generation = 0;
    std::uint32_t sweeps     = 0;   // reported in the log only

    while(true) {
        auto const tick = group.poll();

        if(tick.now >= nextScan && !eth.scanning()) {
            if(auto const r = eth.startScan(); !r) {
                // radio_not_ready while the firmware loads: try again shortly.
                nextScan = tick.now + retryAfter;
                if(r.error() != Eth::ConfigError::radioNotReady) {
                    UC_LOG_W("scan not started: {}", Eth::describe(r.error()));
                }
            } else {
                nextScan = tick.now + scanPeriod;
                ++sweeps;
                eth.led(true);
                UC_LOG_I("sweep #{} started", sweeps);
            }
        }

        // A finished sweep bumps the generation; log the table once per sweep.
        if(eth.scanGeneration() != generation && !eth.scanning()) {
            generation = eth.scanGeneration();
            eth.led(false);
            // A view of the driver's own results table, valid only until the next
            // group.poll(): the next sweep's events overwrite it in place. Logged here,
            // within the turn, never kept.
            auto const found = eth.scanResults();
            UC_LOG_I("sweep #{}: {} networks ({} heard, {} hidden)",
                     sweeps,
                     found.size(),
                     eth.scanHeard(),
                     eth.scanHidden());
            for(auto const& n : found) {
                UC_LOG_I("  {:<32} {:>4} dBm  ch {:>2}  {}",
                         n.name(),
                         n.rssi,
                         n.channel,
                         Kvasir::CYW43::describe(n.security));
            }
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
