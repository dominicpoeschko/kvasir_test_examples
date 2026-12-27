#pragma once
// What the network examples (26..31, 59, 73..75) share: the link driver on its bus, the
// stack's sizing, the node configuration, and a status LED. Each example includes this,
// lists `NetPinConfig, Dma, Spi, Eth` in its Startup list, and constructs its
// `Kvasir::Net::Node<Eth>` in main().
//
// NetPinConfig owns the link's pins only (the W5500's chip select and reset, the radio's
// WL_REG_ON and chip select). Pin::led is not in it: an example that drives the LED - by
// itself, or through LinkLed on a W5500 board - lists HW::LedPinConfig too, on every board,
// so the LED has exactly one owner and a radio board (whose LinkLed drives the radio's own
// LED) configures the external one the same way.
//
// The stack is the net repository's header-only TCP/IP over a bare Ethernet controller:
// everything from ARP up (IPv4, IPv6, DHCP, DNS, mDNS, SNTP, UDP, TCP) runs on the RP2350.
// The link is one of two, chosen by HW::Board::Wifi:
//
//   W5500 boards  the W5500 in MACRAW mode on the board's EthSpiInstance (the queued SPI master,
//                 one request per register or buffer access; HW::NetLink::turn() in the loop)
//   radio boards  the CYW43439 on a half-duplex PIO SPI (the Pico W boards wire it to pins
//                 no SPI block reaches)
//
// Both driver headers are included on every board; `Link<Wifi>` below is the one place
// the choice is made, so an example never asks which board it is on. wiznet_playground is
// the full-size application on the W5500 stack; kvasir_devices' `docs/Net/` describes
// every layer.
#include "Board.hpp"
#include "Entropy.hpp"
#include "WifiNetwork.hpp"

#include <chip/rp_common/FlashRegion.hpp>
#include <chip/rp_common/SPIQueued.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Net/NetFormatters.hpp>
#include <kvasir/Net/NetTraits.hpp>
#include <kvasir/Net/Node.hpp>
#include <kvasir/Net/ServiceGroup.hpp>
#include <kvasir/Net/drivers/Cyw43/Cyw43PioSpi.hpp>
#include <kvasir/Net/drivers/Cyw43/Cyw43Raw.hpp>
#include <kvasir/Net/drivers/Cyw43/Cyw43StoredNetworks.hpp>
#include <kvasir/Net/drivers/W5500_raw.hpp>
#include <kvasir/Runtime/CellStore.hpp>
#include <string_view>
#include <type_traits>

using Clock = HW::SystickClock;

// The two DMA channels the SPI driver moves frames with (TX, RX). An explicit set, so the
// controller's interrupt mask is exactly these two and a second DmaBase elsewhere could
// take others. The interrupt priority is stated: the driver's default is 0, the highest,
// and moving frames should not pre-empt everything else.
struct DmaConfig {
    static constexpr auto channels
      = Kvasir::DMA::Channels<Kvasir::DMA::DMAChannel::ch0, Kvasir::DMA::DMAChannel::ch1>{};
    static constexpr auto callbackFunctionSize = 8;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

struct SpiDmaConfig {
    static constexpr auto channelA = Dma::Channel::ch0;   // TX
    static constexpr auto channelB = Dma::Channel::ch1;   // RX
    static constexpr auto priority = Dma::Priority::high;
};

namespace HW {
/// The link: its pins, its bus and its driver, one specialisation per kind. `Pins` is the
/// board's `Pin::LinkPins` and `BoardT` its `Board`; the bodies name every board fact
/// through those two, which is what keeps them dependent, so only the specialisation
/// `Board::Wifi` selects is instantiated and a W5500 board never has to have `Pin::wl_*`
/// nor a radio board `Pin::eth_*` or `Board::EthSpiInstance`.
template<bool Wifi, typename Pins, typename BoardT>
struct Link;

/// A W5500 Ethernet controller on `Board::EthSpiInstance`.
template<typename Pins, typename BoardT>
struct Link<false, Pins, BoardT> {
    static constexpr std::string_view name = "W5500";

    // The two W5500 lines the application drives itself: chip select and reset, both idle
    // high. The SPI pins are the SPI driver's; the LED is LedPinConfig's (Board.hpp).
    struct PinConfig : PinConfigBase {
        static constexpr auto initStepPinConfig
          = list(makeOutputInitHigh(typename Pins::eth_cs{}),
                 makeOutputInitHigh(typename Pins::eth_rst{}));
    };

    // The W5500's SPI bus. Mode 3 and clk_peri / 8 (18.75 MHz on an RP2350): the chip takes
    // up to 80 MHz and wiznet_playground runs its soldered board at 37.5, but a module on
    // jumper wires wants a margin. Raise it (ClockSpeed / 4) once the wiring is known to
    // carry it.
    struct SpiConfig {
        static constexpr auto clockSpeed = clockSpeedValue;

        static constexpr auto instance        = BoardT::ethSpiInstance;
        static constexpr auto sclkPinLocation = typename Pins::eth_sck{};
        static constexpr auto mosiPinLocation = typename Pins::eth_mosi{};
        static constexpr auto misoPinLocation = typename Pins::eth_miso{};
        static constexpr auto baudRate        = clockSpeedValue / 8;
        static constexpr auto mode            = Kvasir::Hal::ClockMode::mode3;
        static constexpr auto isrPriority     = 1;
    };

    // The queued master: one request in flight (the driver waits for each), a callback of a pointer and a
    // generation (8 bytes). Short register accesses run polled inside submit() (QueueCore's pollUpTo).
    using Spi = Kvasir::SPI::SPIQueued<
      SpiConfig,
      Clock,
      Dma,
      Kvasir::SPI::
        QueuedDma<Dma, SpiDmaConfig::channelA, SpiDmaConfig::channelB, SpiDmaConfig::priority>,
      2,
      8>;

    /// Once a loop turn: the master's timeouts (a lost completion becomes a failed request the driver recovers).
    static void turn() { Spi::turn(); }

    // The driver: the W5500 in MACRAW mode with the software stack on top. Listed in the
    // Startup list for its pin claims (chip select and reset are in PinConfig).
    template<typename Config>
    using Eth = ::W5500Raw<Clock, Spi, typename Pins::eth_cs, typename Pins::eth_rst, Config>;
};

/// The CYW43439 radio on a PIO SPI (Pico W, Pico 2 W).
template<typename Pins, typename BoardT>
struct Link<true, Pins, BoardT> {
    static constexpr std::string_view name = "CYW43439";

    // The radio's two lines the application drives: WL_REG_ON starts low (the driver times
    // the power-up) and chip select idles high. DATA and CLK are the PIO SPI driver's. The
    // board's LED is the radio's WL_GPIO0, driven through eth.led(); the external Pin::led
    // is LedPinConfig's (Board.hpp), as on every board.
    struct PinConfig : PinConfigBase {
        static constexpr auto initStepPinConfig
          = list(makeOutput(typename Pins::wl_on{}), makeOutputInitHigh(typename Pins::wl_cs{}));
    };

    // The radio's bus: a half-duplex SPI in a PIO state machine, at clk_sys / 4 (37.5 MHz on
    // the Pico 2 W, 31.25 MHz on the Pico W), the configuration wiznet_playground validated.
    struct SpiConfig {
        static constexpr auto clockSpeed      = clockSpeedValue;
        static constexpr auto baudRate        = clockSpeedValue / 4;
        static constexpr auto dataPinLocation = typename Pins::wl_data{};
        static constexpr auto sclkPinLocation = typename Pins::wl_clk{};
        static constexpr auto pioInstance     = 0;
        static constexpr auto smInstance      = 0;
    };

    using Spi = Kvasir::CYW43::PioSpi<Clock, SpiConfig>;

    /// The PIO bus is polled inside each transfer: nothing to do once a loop turn.
    static void turn() {}

    // The driver: the CYW43439 with the software stack on top. Listed in the Startup list
    // for its pin claims (chip select, WL_REG_ON and the host-wake line are in PinConfig).
    template<typename Config>
    using Eth = Cyw43Raw<Clock,
                         Spi,
                         typename Pins::wl_cs,
                         typename Pins::wl_on,
                         typename Pins::wl_data,
                         Config>;
};

/// This board's link.
using NetLink = Link<Board::wifi, Pin::LinkPins, Board>;

using NetPinConfig = NetLink::PinConfig;
}   // namespace HW

using Spi = HW::NetLink::Spi;   // the link's bus, in the Startup list as `Spi`

// The stack's sizing. Everything is static, so every buffer, ring and table is sized here;
// the defaults (Kvasir::Net::BaseNetTraits) are those of a full device and the TCP rings
// are what dominates RAM, so the examples cut those to what a handful of connections needs.
// Node logs the footprint at boot.
struct NetSizing : Kvasir::Net::BaseNetTraits {
    static constexpr Kvasir::Net::TcpSizing tcp{.connections = 4,
                                                .listeners   = 2,
                                                .rxBytes     = 2048,
                                                .txBytes     = 2048};
};

// What the driver and the stack are told about this node. `_mac` and `_ip` are consteval
// literals: a malformed address is a build error. DhcpIpConfig{} means DHCPv4; a
// StaticIpConfig{ip, gateway, mask} would fix the address instead.
// this header puts the literals in scope for every net example
using Kvasir::Net::operator""_ip;
using Kvasir::Net::operator""_mac;

struct NetCfg {
    using Traits = Kvasir::Net::ResolvedTraits<NetSizing>;

    // The W5500 needs one; the radio reads its own from OTP and uses this as a fallback.
    static constexpr Kvasir::Net::MacAddress mac = "de:ad:be:ef:00:42"_mac;

    static constexpr std::string_view hostname = "kvasir-example";

    static constexpr Kvasir::Net::DhcpIpConfig ipConfig{};
    static constexpr bool                      enableDhcpv6 = false;

    // Both radio roles compiled in: the net examples join a network (station), 75 serves
    // one. The W5500 driver does not look at this.
    static constexpr Kvasir::CYW43::Roles wifiRoles{};

    // The W5500's SPI clock ceiling: the bus's own rate (Link<false>::SpiConfig, clk_peri / 8).
    // The radio's PIO bus does not look at this.
    static constexpr auto spiCeiling = Kvasir::Units::hertz(HW::NetLink::SpiConfig::baudRate);
};

// A MAC an example makes up has to be one a switch accepts as a station's: bit 0 of the
// first octet clear (unicast, not a group address) and bit 1 set (locally administered, not
// a vendor's OUI).
namespace HW::Detail {
inline constexpr std::byte macGroupBit  = std::byte{0x01};
inline constexpr std::byte macLocalBit  = std::byte{0x02};
inline constexpr std::byte macFirstByte = NetCfg::mac.octets[0];
}   // namespace HW::Detail

static_assert((HW::Detail::macFirstByte & HW::Detail::macGroupBit) == std::byte{0},
              HW::msg("NetCfg::mac must be a unicast address (bit 0 of the first octet clear); "
                      "the first octet is ",
                      std::to_integer<unsigned>(HW::Detail::macFirstByte)));
static_assert((HW::Detail::macFirstByte & HW::Detail::macLocalBit) == HW::Detail::macLocalBit,
              HW::msg("NetCfg::mac must be locally administered (bit 1 of the first octet set); "
                      "the first octet is ",
                      std::to_integer<unsigned>(HW::Detail::macFirstByte)));

// The link driver with this node's configuration, in the Startup list for its pin claims.
using Eth = HW::NetLink::Eth<NetCfg>;

namespace HW {
/// The networks stored on the board (WifiNetwork.hpp says how they get there), in the sectors kvasir_devices' cell
/// names. Only a radio board's image reads them (bringUpLink).
using WifiNetworks
  = Kvasir::Flash::CellStore<Kvasir::Flash::Region<Kvasir::CYW43::StoredNetworks::flashOffset,
                                                   Kvasir::CYW43::StoredNetworks::flashSectors>,
                             Kvasir::CYW43::StoredNetworks>;
// behind the end of a smaller flash its addresses start again at 0: the store would erase the image
static_assert(!Board::wifi
                || Kvasir::CYW43::StoredNetworks::flashOffset
                       + (Kvasir::CYW43::StoredNetworks::flashSectors * Kvasir::Flash::sectorSize)
                     <= Board::flashBytes,
              "the radio's stored networks do not fit into this board's flash");
}   // namespace HW

/// What brings the link up beyond the driver's own bring-up: nothing for a wired link; for a driver that joins a
/// network (the radio), the network stored on the board. Every net example calls this once, after the node exists.
template<typename EthT>
void bringUpLink([[maybe_unused]] EthT& eth) {
    if constexpr(requires { eth.connect(std::string_view{}, std::string_view{}); }) {
        HW::joinStoredNetwork<HW::WifiNetworks>(eth);
    }
}

/// The boot lines every network example prints once the link is up and addressed: the
/// address DHCP gave, the gateway, the resolver, the mDNS name.
template<typename EthT>
void logAddresses([[maybe_unused]] EthT& eth) {
    UC_LOG_I("net: link up, {} / {} via {}, dns {}, mdns {}.local",
             eth.host.ip,
             eth.host.subnet,
             eth.host.gateway,
             eth.host.dnsServer,
             NetCfg::hostname);
}

namespace HW {
/// What every net example does once the node exists - built with the stack's 128-bit key
/// from the TRNG (Entropy.hpp; HW::Trng has to be in the Startup list): bring the link up
/// (bringUpLink: nothing on a wired link, the network stored on the board on the radio). Returns the
/// link driver, which is what the services and the watcher below take.
///
///     [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
///                                                             HW::harvestEntropy()};
///     Eth& eth = HW::startNode(node);
///
/// 73..75 do not join a network (idle radio, a scan, an access point): they skip this.
template<typename NodeT>
auto& startNode(NodeT& node) {
    auto& eth = node.eth();
    bringUpLink(eth);
    return eth;
}

/// The "log it once" of a link: on the tick where the link becomes ready (up and addressed)
/// the addresses go to the log (logAddresses) and onTick() returns true, so the example can
/// do its own once-per-link thing (59 prints the iperf command line); on the tick where it
/// goes away, one warning. Every other tick returns false. An example that only wants the
/// log lines calls it as a statement.
///
///     HW::LinkWatcher<Eth> link{};
///     while(true) {
///         auto const tick = group.poll();
///         if(link.onTick(tick, eth)) { ... }   // or just: link.onTick(tick, eth);
///
/// `tick` is what ServiceGroup::poll() returns (Kvasir::Net::Tick: now, ready, link_changed).
template<typename EthT>
struct LinkWatcher {
    bool wasAddressed{false};

    template<typename TickT>
    bool onTick(TickT const& tick,
                EthT&        eth) {
        // `tick.ready` is the link alone: on a wired board it comes with MACRAW open, seconds
        // before DHCP, and the line then printed 0.0.0.0. Addressed = ready and an IPv4 address.
        bool const addressed = tick.ready && eth.host.hasIp();
        if(addressed == wasAddressed) { return false; }
        wasAddressed = addressed;
        if(addressed) {
            logAddresses(eth);
            return true;
        }
        if(tick.ready) {
            UC_LOG_W("net: address lost");
        } else {
            UC_LOG_W("net: link down");
        }
        return false;
    }
};
}   // namespace HW

/// The link on the LED: a fast blink without a link, a slow one with a link but no address,
/// a short flash every two seconds once addressed. A ServiceGroup member that runs whether
/// the link is up or not (Pump::always), which is the whole point of a link indicator.
///
/// On a radio board this is the radio's own LED (eth.led()); on a W5500 board it is
/// Pin::led, which the example has to have configured (HW::LedPinConfig in its Startup
/// list). The clock is the driver's (`EthT::Clock`); the second parameter is accepted for
/// the examples that spell it out and has to be that same clock.
template<typename EthT, typename ClockT = typename EthT::Clock>
class LinkLed {
    static_assert(std::is_same_v<ClockT,
                                 typename EthT::Clock>,
                  "LinkLed runs on the link driver's clock");

public:
    static constexpr auto pump = Kvasir::Net::Pump::always;

    /// The pattern repeats every `Pattern`, advanced in steps of `Step`; the LED's state is
    /// a function of where in the pattern the step is and of the link's state. Each of the
    /// three figures is a duration, and each has to be whole steps.
    static constexpr auto step        = std::chrono::milliseconds{100};
    static constexpr auto pattern     = std::chrono::seconds{2};
    static constexpr auto noLinkBlink = std::chrono::milliseconds{200};   // 5 Hz: no link
    static constexpr auto noIpOn      = pattern / 2;   // on for a second, off for one: DHCP pending
    static constexpr auto upFlash     = step;          // one flash per pattern: up

    static_assert(pattern % step == std::chrono::milliseconds{0},
                  "the pattern is whole steps");
    static_assert(noLinkBlink % step == std::chrono::milliseconds{0}
                    && (noLinkBlink / 2) % step == std::chrono::milliseconds{0},
                  "the no-link blink is whole steps on and whole steps off");
    static_assert(noIpOn % step == std::chrono::milliseconds{0},
                  "the no-IP phase is whole steps");
    static_assert(upFlash % step == std::chrono::milliseconds{0} && upFlash <= pattern,
                  "the up flash is whole steps within the pattern");

    static constexpr int steps = static_cast<int>(pattern / step);

    explicit LinkLed(EthT& eth) : eth_{eth} {}

    template<typename TickT>
    void service(TickT const& tick) {
        if(tick.now < next_) { return; }
        next_ = tick.now + step;
        step_ = (step_ + 1) % steps;

        auto const elapsed = step_ * step;   // into the pattern
        bool       on      = false;
        if(!eth_.ready()) {
            on = (elapsed % noLinkBlink) < noLinkBlink / 2;
        } else if(!eth_.host.hasIp()) {
            on = elapsed < noIpOn;
        } else {
            on = elapsed < upFlash;
        }
        if constexpr(requires { eth_.led(on); }) {
            eth_.led(on);   // the radio's own LED (WL_GPIO0 on a Pico W)
        } else if(on) {
            apply(set(HW::Pin::led{}));
        } else {
            apply(clear(HW::Pin::led{}));
        }
    }

private:
    EthT&                       eth_;
    typename ClockT::time_point next_{};
    int                         step_{};
};
