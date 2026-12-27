// 236_net_mdns_lookup: names of other hosts looked up from the board - `kvasir-peer.local` by asking the link itself
// (multicast DNS: no server, no configuration), any other name by asking the network's DNS server. 26_net_hello
// answers for the board's own `.local` name; this one asks for somebody else's.
//
// What it shows
//   - ServiceSizing::mdnsQueries: lookups the mDNS querier runs at once. It is 0 by default, and then no querier is in
//     the image; the example's own sizing (`LookupSizing : NetSizing`) asks for two
//   - node.host().mdnsResolver().lookup(name, wantV6): the one-shot query of RFC 6762 section 5.1. Two lookups run
//     side by side here, the peer's IPv4 address (an A record) and its IPv6 one (AAAA)
//   - which resolver takes which name: Kvasir::Net::mdns::inLocal(). The querier refuses a name outside `.local`, and
//     a DNS server knows nothing of one inside it (RFC 6762 section 3)
//   - a lookup is a value that owns its slot: polled with done(), read with address() or status(), given back with
//     reset() or by its destructor. Nothing waits: the loop runs on meanwhile
//   - how a lookup ends without an address: `timedOut` when nobody answered in three seconds, `noData` when the host
//     says it has no address of that family. Both are answers to log, not errors to stop on: the next round asks again
//
//   avahi-publish -a -R kvasir-peer.local <the PC's address>     # the PC answers for the name
#include "Net.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Net/Mdns.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <string_view>

using namespace std::chrono_literals;

struct LookupSizing : NetSizing {
    // One slot for each `.local` question of a round (`questions` below).
    static constexpr Kvasir::Net::ServiceSizing services{.mdnsQueries = 2};
};

struct LookupCfg : NetCfg {
    using Traits = Kvasir::Net::ResolvedTraits<LookupSizing>;
};

using LookupEth = HW::NetLink::Eth<LookupCfg>;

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
                                         LookupEth>;

namespace {
// How often every name is asked for again. An mDNS lookup is over after three seconds at the latest.
constexpr auto askPeriod = 10s;

struct Question {
    std::string_view name;
    bool             wantV6{false};
};

constexpr std::array questions{
  Question{.name = "kvasir-peer.local"},
  Question{.name = "kvasir-peer.local", .wantV6 = true},
  Question{.name = "pool.ntp.org"}
};

/// Asks every question when told to, each of the resolver its name belongs to, and logs how each one ended. A
/// ServiceGroup member: service() only looks whether an answer is there.
template<typename HostServices>
class NameLookups {
public:
    explicit NameLookups(HostServices& host) : host_{host} {}

    template<typename TimePoint>
    void ask(TimePoint now) {
        for(std::size_t i = 0; i < questions.size(); ++i) {
            auto const& question = questions[i];
            auto&       asked    = asked_[i];
            if(asked.onTheLink || asked.fromServer) { continue; }   // the last round's is still out
            asked.at = now;

            auto const name = Kvasir::Net::DnsName::fromText(question.name);
            if(name && Kvasir::Net::mdns::inLocal(*name)) {
                asked.onTheLink = host_.mdnsResolver().lookup(question.name, question.wantV6);
            } else {
                asked.fromServer = host_.dns().lookup(question.name, question.wantV6);
            }
            if(!asked.onTheLink && !asked.fromServer) {
                UC_LOG_W("{}: not asked, no lookup slot is free", question.name);
            }
        }
    }

    template<typename TickT>
    void service(TickT const& tick) {
        for(std::size_t i = 0; i < questions.size(); ++i) {
            collect("mdns", questions[i], asked_[i].onTheLink, tick.now - asked_[i].at);
            collect("dns", questions[i], asked_[i].fromServer, tick.now - asked_[i].at);
        }
    }

private:
    struct Asked {
        typename HostServices::time_point at{};
        typename HostServices::MdnsLookup onTheLink{};
        typename HostServices::Lookup     fromServer{};
    };

    template<typename Lookup,
             typename Duration>
    static void collect(std::string_view from,
                        Question const&  question,
                        Lookup&          lookup,
                        Duration         took) {
        if(!lookup.done()) { return; }
        auto const elapsed            = std::chrono::duration_cast<std::chrono::milliseconds>(took);
        std::string_view const family = question.wantV6 ? "IPv6" : "IPv4";
        if(auto const address = lookup.address()) {
            UC_LOG_I("{}: {} {} is {}, after {}", from, question.name, family, *address, elapsed);
        } else {
            UC_LOG_W("{}: {} {}: {} after {}",
                     from,
                     question.name,
                     family,
                     lookup.status(),
                     elapsed);
        }
        lookup.reset();   // the slot goes back: the next round needs it
    }

    HostServices&                       host_;
    std::array<Asked, questions.size()> asked_{};
};

template<typename HostServices>
NameLookups(HostServices&) -> NameLookups<HostServices>;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("236_net_mdns_lookup: {} lookups every {}, {} at once by mDNS",
             questions.size(),
             askPeriod,
             LookupCfg::Traits::mdnsQueries);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<LookupEth> node{{.hostname = NetCfg::hostname},
                                                                   HW::harvestEntropy()};
    LookupEth&                                                eth = HW::startNode(node);

    NameLookups               names{node.host()};
    LinkLed<LookupEth, Clock> led{eth};

    Kvasir::Net::ServiceGroup group{node, names, led};

    HW::LinkWatcher<LookupEth> link{};
    HW::Every<Clock>           again{askPeriod, Clock::now() + askPeriod};

    while(true) {
        auto const tick = group.poll();
        // The first round as soon as the board has an address, the next ones by the clock.
        if(link.onTick(tick, eth)) {
            names.ask(tick.now);
            again.skipTo(tick.now);
        }
        if(again.due(tick.now) && eth.host.hasIp()) { names.ask(tick.now); }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
