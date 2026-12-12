// 73_wifi_blink: the Pico 2 W's LED. It is not on a GPIO: it hangs off the CYW43439 radio
// (WL_GPIO0), so blinking it means bringing the radio up over its PIO SPI bus, loading its
// firmware, and setting a GPIO on the far side of that bus. pico-examples' pico_w/wifi/blink.
//
// What it shows
//   - the radio as a Startup-list peripheral pair: Kvasir::CYW43::PioSpi (the half-duplex
//     bus in PIO0 SM0) and Cyw43Raw (kvasir/Net/drivers/Cyw43), whose bring-up downloads the
//     firmware and the CLM blob; no network is joined here
//   - eth.led(on): the request is remembered and sent once the firmware is up and with
//     the driver's next poll, which is why the driver is polled (Kvasir::Net::Node::poll()) even
//     for a blink; before the firmware answers the LED simply stays off. The external
//     Pin::led is not touched, so no LedPinConfig
//   - the same Net.hpp the other examples use (the pico2_w branch)
#include "Net.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <string_view>

using namespace std::chrono_literals;

namespace {
// The blink: one full period, and the half of it the LED stays in each state.
constexpr auto blinkPeriod = 1s;
constexpr auto halfPeriod  = blinkPeriod / 2;
}   // namespace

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

int main() {
    HW::logBoardBanner();
    UC_LOG_I("73_wifi_blink: the LED behind the radio, every {}", blinkPeriod);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    Eth&                                                eth = node.eth();
    // No HW::startNode(): the radio comes up and stays idle, no network joined.

    Kvasir::Net::ServiceGroup group{node};

    HW::Every<Clock> half{halfPeriod};
    bool             on = false;

    while(true) {
        auto const tick = group.poll();
        if(half.due(tick.now)) {
            on = !on;
            eth.led(on);
        }
        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
