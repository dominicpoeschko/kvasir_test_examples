// 29_net_http_server: a web page from the board. GET / shows the uptime, the chip
// temperature and the LED; /led/on, /led/off and /led/toggle switch the LED and redirect
// back. One request at a time, no keep-alive, a few hundred bytes of RAM.
//
// What it shows
//   - HTTP as a TCP service: take one connection from the port, collect the request until
//     the blank line, route on the request line, assemble the reply, drain it across
//     passes, close. kvasir_devices' HttpText does the parsing that must be right
//     (request line, header end, percent decoding, escaping); the server is these forty
//     lines. The connection's deadline moves with progress in either direction, so a slow
//     peer is not cut off mid-reply and a stalled one is dropped
//   - Kvasir::Net::TextWriter: a fixed buffer that assembles the reply and never overruns
//   - PortClass::service for a port that answers one small request at a time and should
//     never reserve the pool's bulk resources, declared once and passed to node.tcp()
//   - a page that is a flash constant; only the numbers are written at run time; the
//     temperature as signed tenths (HW::Adc::toDeciCelsius), so a cold board reads "-3.2"
//   - the link on the LED as in 26_net_hello (LinkLed, HW::LedPinConfig - which is also
//     what lets the page's /led/* drive Pin::led on every board)
//
//   http://kvasir-example.local/
#include "AdcChannels.hpp"
#include "Buses.hpp"
#include "Net.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Net/HttpText.hpp>
#include <kvasir/Net/TextWriter.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <span>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

using Adc = Kvasir::ADC::ADCBase<HW::AdcConfig<true>>;   // the temperature sensor only

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::NetPinConfig,
                                         HW::LedPinConfig,   // /led/* and LinkLed drive Pin::led
                                         HW::Trng,           // Entropy.hpp keys the stack from it
                                         Dma,
                                         Spi,
                                         Adc,
                                         Eth>;

namespace {
constexpr std::uint16_t httpPort = 80;

// One small request at a time on a port that must never reserve the pool's bulk
// resources: the class is named once here, the server declares it and node.tcp() is
// handed the same name, so the call site and the service cannot disagree.
constexpr auto httpPortClass = Kvasir::Net::PortClass::service;

template<typename Port>
class HttpServer {
public:
    using Stream = typename Port::Stream;

    static constexpr auto portClass = httpPortClass;

    // A browser sends a kilobyte of headers before anything else; sizing this for the
    // request line alone is how a page works from curl and not from a phone.
    static constexpr std::size_t requestSize = 1024;

    // A connection that has made no progress - neither sent a byte of its request nor
    // taken a byte of the reply - for this long is dropped.
    static constexpr auto requestTimeout = 5s;

    explicit HttpServer(Port port) : port_{std::move(port)} {}

    template<typename TickT>
    void service(TickT const& tick) {
        if(!conn_) {
            conn_ = port_.take();
            if(conn_) {
                deadline_ = tick.now + requestTimeout;
                used_     = 0;
                sent_     = 0;
                answered_ = false;
                head_.clear();
                body_.clear();
            }
        }
        if(!conn_) { return; }

        bool progressed = false;
        if(answered_) {
            progressed = drain();
        } else if(conn_.open()) {
            progressed = collect();
        }
        // The deadline follows progress in either direction: a peer still sending its
        // request or still taking a large reply is not dropped for being slow, one that
        // stalls for RequestTimeout is.
        if(progressed) { deadline_ = tick.now + requestTimeout; }

        if(conn_ && (conn_.closed() || tick.now >= deadline_)) { release(); }
    }

    [[nodiscard]] std::uint32_t requests() const { return requests_; }

    /// What /led/* last set. The loop logs it; nothing else outside needs it.
    [[nodiscard]] bool led() const { return ledOn_; }

private:
    static constexpr std::string_view pageHead{
      "<!doctype html><meta charset=utf-8><meta name=viewport content=\"width=device-width\">"
      "<title>kvasir-example</title>"
      "<style>body{font:16px system-ui;margin:2em}a{padding:.4em .8em;border:1px solid #888;"
      "border-radius:4px;text-decoration:none;color:inherit}</style>"
      "<h1>kvasir-example</h1>"};

    /// Receive what the peer has sent; true when it was something.
    bool collect() {
        auto const  room = std::span{request_}.subspan(used_);
        std::size_t got  = 0;
        if(!room.empty()) {
            got = conn_.receive(std::as_writable_bytes(room)).size();
            used_ += got;
        }

        std::string_view const pending{request_.data(), used_};
        if(!Kvasir::Net::http::headersEnd(pending)) {
            if(used_ >= request_.size()) { respond("431 Request Header Fields Too Large", ""); }
            return got > 0;
        }
        auto const line = Kvasir::Net::http::parseRequestLine(pending);
        if(!line) {
            respond("400 Bad Request", "");
            return got > 0;
        }
        ++requests_;
        route(line->method, Kvasir::Net::http::pathOf(line->target));
        return got > 0;
    }

    void setLed(bool on) {
        ledOn_ = on;
        if(on) {
            apply(set(HW::Pin::led{}));
        } else {
            apply(clear(HW::Pin::led{}));
        }
    }

    void route(std::string_view method,
               std::string_view path) {
        UC_LOG_I("http: {} {}", method, path);
        if(method != "GET") { return respond("405 Method Not Allowed", ""); }
        if(path == "/") { return page(); }
        if(path == "/led/on" || path == "/led/off" || path == "/led/toggle") {
            setLed(path == "/led/on" ? true : path == "/led/off" ? false : !ledOn_);
            return respond("303 See Other", "Location: /\r\n");
        }
        respond("404 Not Found", "");
    }

    void page() {
        // The sensor's channel is the chip's to say (4 on the A variants, 8 on the RP2350B).
        // Tenths of a degree, signed and rounded, for a page that has no float formatting;
        // the datasheet's formula is in common/Units.hpp, once, in quantities. The sign is
        // written on its own and the digits are the magnitude's.
        auto const deci   = HW::Adc::toDeciCelsius(Adc::readOnce<HW::Adc::tempChannel>());
        auto const tenths = static_cast<std::uint32_t>(deci < 0 ? -deci : deci);
        auto const uptime
          = std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch());

        body_.put(pageHead);
        body_.put("<p>uptime ");
        body_.putUint(static_cast<std::uint32_t>(uptime.count()));
        body_.put(" s<p>chip temperature ");
        body_.put(deci < 0 ? "-" : "");
        body_.putUint(tenths / 10);
        body_.put(".");
        body_.putUint(tenths % 10);
        body_.put(" &deg;C<p>LED is <b>");
        body_.put(ledOn_ ? "on" : "off");
        body_.put(
          "</b> &nbsp; <a href=/led/on>on</a> <a href=/led/off>off</a> "
          "<a href=/led/toggle>toggle</a>\n");
        respond("200 OK", "Content-Type: text/html; charset=utf-8\r\n");
    }

    void respond(std::string_view status,
                 std::string_view extraHeaders) {
        head_.clear();
        head_.put("HTTP/1.1 ");
        head_.put(status);
        head_.put("\r\nConnection: close\r\nCache-Control: no-store\r\n");
        head_.put(extraHeaders);
        head_.put("Content-Length: ");
        head_.putUint(static_cast<std::uint32_t>(body_.size()));
        head_.put("\r\n\r\n");
        answered_ = true;
        (void)drain();   // the first slice goes now; service() refreshes the deadline
    }

    /// Hand the send queue as much of the reply as it takes; true when it took some.
    /// Releases the connection once everything is queued.
    bool drain() {
        auto const before = sent_;
        auto const head   = head_.view();
        if(sent_ < head.size()) {
            sent_ += conn_.send(head.substr(sent_));
            if(sent_ < head.size()) { return sent_ != before; }
        }
        auto const at   = sent_ - head.size();
        auto const body = body_.view();
        if(at < body.size()) { sent_ += conn_.send(body.substr(at)); }
        if(sent_ >= head.size() + body.size()) { release(); }
        return sent_ != before;
    }

    void release() {
        if(conn_ && !conn_.closed()) { conn_.close(); }
        conn_ = Stream{};
    }

    Port                          port_;
    Stream                        conn_{};
    typename Clock::time_point    deadline_;
    std::array<char, requestSize> request_{};
    std::size_t                   used_{};
    Kvasir::Net::TextWriter<256>  head_{};
    Kvasir::Net::TextWriter<1024> body_{};
    std::size_t                   sent_{};
    bool                          answered_{};
    std::uint32_t                 requests_{};
    bool                          ledOn_{};
};

template<typename Port>
HttpServer(Port) -> HttpServer<Port>;

constexpr auto statsPeriod = 10s;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("29_net_http_server: http://{}.local/ (port {}), stats every {}",
             NetCfg::hostname,
             httpPort,
             statsPeriod);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    Eth&                                                eth = HW::startNode(node);

    HttpServer          http{node.tcp(httpPort, httpPortClass)};
    LinkLed<Eth, Clock> led{eth};

    Kvasir::Net::ServiceGroup group{node, http, led};

    HW::LinkWatcher<Eth> link{};
    HW::Every<Clock>     stats{statsPeriod, Clock::now() + statsPeriod};

    while(true) {
        auto const tick = group.poll();
        link.onTick(tick, eth);

        if(stats.due(tick.now)) {
            UC_LOG_I("http: {} requests, led {}", http.requests(), http.led());
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
