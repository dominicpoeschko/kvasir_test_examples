// 228_net_warm_restart: a restart the firmware plans keeps the Ethernet link. The board comes up on the network, runs
// 20 s, and restarts itself as a planned reset (a firmware update or a settings change would do the same); after that
// restart the W5500 is not reset - the link stays up, the host never sees it go, and DHCP answers the first DISCOVER.
//
// What it shows
//   - Kvasir::Runtime::Standard's BootGuard: Guard::plannedReset() before the reboot, Guard::report().verdict ==
//     planned after it - the one way a boot knows its restart was asked for, not a power-on, fault or watchdog
//   - W5500Raw::startWarm() before the first poll: a chip that answers (VERSIONR 0x04) with its link up keeps its
//     PHY - socket 0 is closed and opened again in MACRAW, no RSTn pulse, no MR.RST; anything else takes the cold
//     path (the pulse, the 1.5 s autonegotiation)
//   - the time from boot to an address, cold and warm: the time stamp of LinkWatcher's "net: link up" line
//   - on a radio board (no W5500) the example builds and restarts, the link is the radio's and comes up cold
#include "Net.hpp"

#include <chrono>
#include <kvasir/Runtime/Standard.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>

using namespace std::chrono_literals;

using Runtime = Kvasir::Runtime::Standard<Clock>;
using Guard   = Runtime::Guard;

namespace {
// How long the board runs before it restarts itself.
constexpr auto runFor = 20s;

// The W5500's driver can keep its chip; the radio's cannot. A template, so the branch the board's link driver lacks is
// never instantiated.
template<typename Link>
void startWarmWhenPlanned(Link& link,
                          bool  planned) {
    if constexpr(requires { link.startWarm(); }) {
        if(planned) { link.startWarm(); }
    }
}
}   // namespace

using Startup
  = Kvasir::Startup::Startup<HW::ClockSettings,
                             Clock,
                             HW::ComBackend,
                             Runtime,   // fault handler, stack protector, boot guard, boot report
                             HW::NetPinConfig,
                             HW::Trng,   // Entropy.hpp keys the stack from it
                             Dma,
                             Spi,
                             Eth>;   // for its pin claims: CS and RST

int main() {
    HW::logBoardBanner();

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    bool const planned = Guard::report().verdict == Kvasir::BootGuard::Verdict::planned;
    startWarmWhenPlanned(node.eth(), planned);
    UC_LOG_I("228_net_warm_restart: boot {}, {} - a W5500 starts {}",
             Guard::report().state.bootCount,
             Guard::report().verdict,
             planned ? "warm" : "cold");
    Eth& eth = HW::startNode(node);

    Kvasir::Net::ServiceGroup group{node};
    HW::LinkWatcher<Eth>
               link{};   // "net: link up, <address>": its time stamp is the time to an address
    auto const start = Clock::now();

    while(true) {
        auto const tick = group.poll();
        link.onTick(tick, eth);
        if(tick.now - start >= runFor) {
            UC_LOG_I("228_net_warm_restart: restarting (planned)");
            Guard::plannedReset();
            Kvasir::Bootrom::reboot();
        }
        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
