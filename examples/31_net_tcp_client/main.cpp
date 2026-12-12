// 31_net_tcp_client: the board as a client. It connects to a host on the LAN, sends a line
// of telemetry every two seconds, logs whatever comes back, and reconnects with a backoff
// when the connection fails or the peer hangs up. pico-examples' tcp_client.
//
//   nc -l 5000            # on the host named below, before or after the board boots
//
// What it shows
//   - Kvasir::Net::TcpClient (node.tcp_client()): one outbound connection with every phase
//     and every failure named: resolving, connecting, established, closing, closed, failed;
//     failure() says whether a connection was ever made, reason() how one ended
//   - connect(IpAddr, port) with an address parsed at compile time ("192.168.1.10"_ip);
//     connect(name, port) would resolve a name first (the resolver comes from DHCP);
//     `client.service(tick)` every pass moves it along
//   - a reconnect policy: try, and on failure wait 1, 2, 4 ... 30 s before trying again
//   - the stream's send() and receive(): a short write is a value, not an error; the line
//     is assembled in a Kvasir::Net::TextWriter whose capacity is asserted against the line's
//     worst case, so its clamp can never fire
//   - the die temperature through Adc::readOnce<Channel>(): the sensor's channel is the
//     chip package's, checked against the ADC config at compile time; signed tenths of a
//     degree (HW::Adc::toDeciCelsius), so a cold board sends "-3.2"
//   - HW::startNode, HW::LinkWatcher and LinkLed (HW::LedPinConfig) as in 26_net_hello
#include "AdcChannels.hpp"
#include "Buses.hpp"
#include "Net.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Net/TcpClient.hpp>
#include <kvasir/Net/TextWriter.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <span>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

namespace {
// Where to connect: a dotted address, checked at compile time by the _ip literal. A name
// would go through connect(name, port) and the network's DNS instead (mDNS names such as
// "mypc.local" are not resolved by this client).
constexpr Kvasir::Net::IpAddr targetHost{"192.168.1.10"_ip};
constexpr std::uint16_t       targetPort  = 5000;
constexpr auto                sendPeriod  = 2s;
constexpr auto                statsPeriod = 10s;

// The reconnect backoff: doubled per failure, from FirstBackoff up to MaxBackoff.
constexpr std::chrono::milliseconds firstBackoff = 1s;
constexpr std::chrono::milliseconds maxBackoff   = 30s;

// The telemetry line's writer, and its worst case: the hostname, three 32-bit decimals
// (ten digits each), a sign, one digit of tenths and the words between. The writer clamps
// rather than overruns, and this is what makes the clamp unreachable.
constexpr std::size_t lineCapacity  = 96;
constexpr std::size_t decimalDigits = 10;   // 4294967295
constexpr std::size_t lineWorstCase
  = NetCfg::hostname.size() + std::string_view{" line "}.size() + decimalDigits
  + std::string_view{" uptime "}.size() + decimalDigits + std::string_view{" temp -"}.size()
  + decimalDigits + std::string_view{"."}.size() + 1 + std::string_view{"\n"}.size();
static_assert(lineWorstCase <= lineCapacity,
              HW::msg("a telemetry line can be ",
                      lineWorstCase,
                      " bytes, the TextWriter holds ",
                      lineCapacity));
}   // namespace

using Adc = Kvasir::ADC::ADCBase<HW::AdcConfig<true>>;   // the temperature sensor only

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
                                         Adc,
                                         Eth>;

namespace {
/// The client as a service: owns the TcpClient, the reconnect timer and the send timer.
template<typename Client>
class Telemetry {
public:
    using State = typename Client::State;

    explicit Telemetry(Client client) : client_{std::move(client)} {}

    template<typename TickT>
    void service(TickT const& tick) {
        client_.service(tick);

        switch(client_.state()) {
        case State::idle:
            if(tick.now >= retryAt_) {
                UC_LOG_I("tcp client: connecting to {}:{}", targetHost, targetPort);
                if(!client_.connect(targetHost, targetPort)) { fail(tick.now); }
            }
            break;

        case State::resolving:
        case State::connecting: break;

        case State::established:
            if(!wasUp_) {
                wasUp_   = true;
                backoff_ = firstBackoff;
                ++connections_;
                UC_LOG_I("tcp client: connected");
            }
            send(tick.now);
            receive();
            break;

        case State::closing: break;

        case State::closed:
            UC_LOG_I("tcp client: the peer closed the connection");
            wasUp_ = false;
            client_.reset();
            retryAt_ = tick.now + backoff_;
            break;

        case State::failed:
            UC_LOG_W("tcp client: {} ({}), next try in {}",
                     Kvasir::Net::describe(client_.failure()),
                     client_.reason(),
                     backoff_);
            fail(tick.now);
            break;
        }
    }

    [[nodiscard]] std::uint32_t connections() const { return connections_; }

    [[nodiscard]] std::uint32_t linesSent() const { return lines_; }

private:
    void fail(typename Clock::time_point now) {
        wasUp_ = false;
        client_.reset();
        retryAt_ = now + backoff_;
        backoff_ = std::min(backoff_ * 2, maxBackoff);
    }

    void send(typename Clock::time_point now) {
        if(!nextSend_.due(now)) { return; }
        // One line per period from now, not a catch-up: the lines that fell into an
        // outage are not owed to the peer, and the next one carries a fresh reading.
        nextSend_.skipTo(now);

        // The sensor's channel comes from the chip package (4 on an RP2350A, 8 on the B
        // variant) and is checked against the ADC config at compile time. Tenths of a
        // degree, signed and rounded, for a line that has no float formatting; the
        // datasheet's formula is in common/Units.hpp, once, in quantities. The sign is
        // written on its own and the digits are the magnitude's.
        auto const deci   = HW::Adc::toDeciCelsius(Adc::readOnce<HW::Adc::tempChannel>());
        auto const tenths = static_cast<std::uint32_t>(deci < 0 ? -deci : deci);
        auto const uptime
          = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch());

        // The line, in a TextWriter: text and decimal numbers into a fixed buffer that
        // clamps rather than overruns (and cannot, see LineWorstCase).
        Kvasir::Net::TextWriter<lineCapacity> line{};
        line.put(NetCfg::hostname);
        line.put(" line ");
        line.putUint(++lines_);
        line.put(" uptime ");
        line.putUint(static_cast<std::uint32_t>(uptime.count()));
        line.put(deci < 0 ? " temp -" : " temp ");
        line.putUint(tenths / 10);
        line.put(".");
        line.putUint(tenths % 10);
        line.put("\n");

        // A short write is a value: whatever the send queue did not take is dropped here,
        // and the next line carries a fresh reading anyway.
        auto const accepted = client_.stream().send(line.view());
        if(accepted < line.size()) {
            UC_LOG_W("tcp client: send queue took {} of {} bytes", accepted, line.size());
        }
    }

    void receive() {
        std::array<std::byte, 128> in{};
        auto const                 got = client_.stream().receive(std::span<std::byte>{in});
        if(!got.empty()) {
            UC_LOG_I("tcp client: {} bytes from the peer: {}",
                     got.size(),
                     std::string_view{reinterpret_cast<char const*>(got.data()), got.size()});
        }
    }

    Client                     client_;
    bool                       wasUp_{false};
    std::chrono::milliseconds  backoff_{firstBackoff};
    typename Clock::time_point retryAt_;
    HW::Every<Clock>           nextSend_{sendPeriod};
    std::uint32_t              connections_{};
    std::uint32_t              lines_{};
};

template<typename Client>
Telemetry(Client) -> Telemetry<Client>;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("31_net_tcp_client: telemetry to {}:{} every {}", targetHost, targetPort, sendPeriod);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    Eth&                                                eth = HW::startNode(node);

    Telemetry           telemetry{node.tcpClient({.connectTimeout = 5s})};
    LinkLed<Eth, Clock> led{eth};

    Kvasir::Net::ServiceGroup group{node, telemetry, led};

    HW::LinkWatcher<Eth> link{};
    HW::Every<Clock>     stats{statsPeriod, Clock::now() + statsPeriod};

    while(true) {
        auto const tick = group.poll();
        link.onTick(tick, eth);

        if(stats.due(tick.now)) {
            UC_LOG_I("tcp client: {} connections so far, {} lines sent",
                     telemetry.connections(),
                     telemetry.linesSent());
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
