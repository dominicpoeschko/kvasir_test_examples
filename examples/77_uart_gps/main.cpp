// 77_uart_gps: a GNSS module on the UART instead of I2C. The same NMEA and UBX framers that
// 53_i2c_gps and i2c_testing's SAM-M8Q feed from an I2C Stream group are fed here one byte at a
// time from the UART's receive queue: GGA and RMC are logged from the NMEA text any receiver
// sends, and a u-blox receiver is additionally asked for UBX-NAV-PVT, whose decoded fix is logged
// once a second. The UART is a DMA stream (chip/rp_common/UARTStream.hpp): the framers read the
// receive ring in place. A module that is not a u-blox (a PA1010D's UART, a NEO-6 clone that
// ignores UBX) simply never acknowledges and stays on NMEA.
//
// What it shows
//   - Kvasir::Gnss::Nmea and Kvasir::Gnss::Ubx (kvasir_devices/src/kvasir/Devices/Gnss/): the
//     framers do not know the transport. push(byte) takes the bytes of Uart::readReserve(), a
//     span of the DMA's receive ring, and abandon() drops a half sentence and a half frame when
//     the stream's loss counters (rxLost()) moved -- the bytes after a loss do not belong to
//     what came before
//   - both framers on one stream: a u-blox UART port sends NMEA and UBX interleaved, and each
//     framer skips what the other takes
//   - Gnss::Ublox::cfgMsg: a UBX command built and checksummed at compile time, sent until the
//     receiver answers it with UBX-ACK-ACK -- the module may be powered after the board
//   - Gnss::Ublox::decodeNavPvt: the fix in the library's units (MicroDegree, MilliMetre), and
//     the Gga / Rmc field enumerators on the NMEA side
#include "Board.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <algorithm>
#include <array>
#include <chip/rp_common/UARTStream.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/Gnss/Nmea.hpp>
#include <kvasir/Devices/Gnss/Ubx.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

namespace HW {
// UART0 on the board's TX/RX pins at 9600 8N1, what u-blox, MediaTek and most breakout
// modules start at.
struct UartConfig {
    static constexpr auto clockSpeed = clockSpeedValue;

    static constexpr auto instance      = Board::uartInstance;
    static constexpr auto txPinLocation = Pin::uart_tx{};
    static constexpr auto rxPinLocation = Pin::uart_rx{};
    static constexpr auto baudRate      = 9'600;
    static constexpr auto dataBits      = Kvasir::Hal::Uart::DataBits::bits8;
    static constexpr auto parity        = Kvasir::Hal::Uart::Parity::none;
    static constexpr auto stopBits      = Kvasir::Hal::Uart::StopBits::stop1;
    static constexpr auto isrPriority   = 3;
};
}   // namespace HW

using Clock = HW::SystickClock;

struct DmaConfig {
    static constexpr auto numberOfChannels     = 2;
    static constexpr auto callbackFunctionSize = 4;
    static constexpr auto isrPriority          = 3;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

// A 1024-byte receive ring, about a second of the stream at 9600 baud, read in place; 64 bytes of
// transmit buffer for the one command.
using Uart = Kvasir::UART::UartStream<HW::UartConfig,
                                      Clock,
                                      Dma,
                                      Kvasir::UART::TxStream<Dma::Channel::ch0, 64>,
                                      Kvasir::UART::RxRing<Dma::Channel::ch1, 1024>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Uart>;

namespace {
namespace Gnss  = Kvasir::Gnss;
namespace Ublox = Kvasir::Gnss::Ublox;

using Nmea = Gnss::Nmea<>;
using Ubx  = Gnss::Ubx<>;

// UBX-NAV-PVT once per navigation solution, on the port the command arrives on: this UART.
constexpr auto enableNavPvt = Ublox::cfgMsg(Ublox::navPvtClass, Ublox::navPvtId, 1);

constexpr auto askEvery     = 2s;   // until the receiver acknowledges
constexpr auto statusPeriod = 10s;

std::string_view orDash(std::string_view f) { return f.empty() ? std::string_view{"-"} : f; }

/// UBX-ACK-ACK's payload names the message acknowledged: class, id.
bool acknowledges(Gnss::UbxMessage const& m,
                  std::uint8_t            cls,
                  std::uint8_t            id) {
    return m.is(Ublox::ackClass, Ublox::ackAck) && m.payload.size() >= 2
        && m.payload[0] == std::byte{cls} && m.payload[1] == std::byte{id};
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "77_uart_gps: UART{} at {} baud 8N1, module TX to board RX (GPIO{}), module RX to "
      "board TX (GPIO{})",
      HW::UartConfig::instance,
      HW::UartConfig::baudRate,
      Kvasir::Io::pinNumber(HW::Pin::uart_rx{}),
      Kvasir::Io::pinNumber(HW::Pin::uart_tx{}));

    // write() copies it into the stream's transmit buffer.
    std::array<std::byte, enableNavPvt.size()> command{};
    std::ranges::transform(enableNavPvt, command.begin(), [](std::uint8_t b) {
        return std::byte{b};
    });

    Nmea nmea{};
    Ubx  ubx{};

    HW::Every<Clock> ask{askEvery};
    HW::Every<Clock> status{statusPeriod, Clock::now() + statusPeriod};

    bool          navPvtOn = false;
    std::uint32_t losses   = 0;
    std::uint32_t lossSeen = 0;
    std::uint32_t navPvts  = 0;
    std::uint32_t others   = 0;

    auto const onSentence = [&](Nmea const& n) {
        if(n.is("GGA")) {
            auto const quality = n.field(Gnss::Gga::quality);
            bool const fixed   = !quality.empty() && quality != "0";
            // A u-blox that sends NAV-PVT drives the LED from that; anything else from GGA.
            if(!navPvtOn) {
                if(fixed) {
                    apply(set(HW::Pin::led{}));
                } else {
                    apply(clear(HW::Pin::led{}));
                }
            }
            UC_LOG_I("GGA {} UTC: fix {}, {} {} {} {}, {} satellites, altitude {} m",
                     orDash(n.field(Gnss::Gga::time)),
                     fixed,
                     orDash(n.field(Gnss::Gga::latitude)),
                     orDash(n.field(Gnss::Gga::latitudeHemisphere)),
                     orDash(n.field(Gnss::Gga::longitude)),
                     orDash(n.field(Gnss::Gga::longitudeHemisphere)),
                     orDash(n.field(Gnss::Gga::satellites)),
                     orDash(n.field(Gnss::Gga::altitude)));
        } else if(n.is("RMC")) {
            UC_LOG_I("RMC {} UTC, date {}: status {}, {} knots",
                     orDash(n.field(Gnss::Rmc::time)),
                     orDash(n.field(Gnss::Rmc::date)),
                     orDash(n.field(Gnss::Rmc::status)),
                     orDash(n.field(Gnss::Rmc::speed)));
        } else {
            ++others;
        }
    };

    auto const onFrame = [&](Gnss::UbxMessage const& m) {
        if(acknowledges(m, Ublox::cfgClass, Ublox::cfgMsgId)) {
            if(!navPvtOn) { UC_LOG_I("u-blox receiver: NAV-PVT enabled on this UART"); }
            navPvtOn = true;
        } else if(m.is(Ublox::ackClass, Ublox::ackNak)) {
            UC_LOG_W("u-blox receiver: ACK-NAK");
        } else if(m.is(Ublox::navPvtClass, Ublox::navPvtId)) {
            ++navPvts;
            auto const pvt = Ublox::decodeNavPvt(m.payload);
            bool const fix
              = pvt.fixOk && !pvt.invalidLlh
             && (pvt.fixType == Ublox::FixType::fix3d || pvt.fixType == Ublox::FixType::fix2d);
            if(fix) {
                apply(set(HW::Pin::led{}));
            } else {
                apply(clear(HW::Pin::led{}));
            }
            UC_LOG_I(
              "NAV-PVT {:04}-{:02}-{:02} {:02}:{:02}:{:02} UTC: {}, {} satellites, lat {} "
              "lon {} microdegrees, {} mm above sea level, +-{} mm, {} mm/s",
              static_cast<int>(pvt.date.year()),
              static_cast<unsigned>(pvt.date.month()),
              static_cast<unsigned>(pvt.date.day()),
              pvt.hour.count(),
              pvt.minute.count(),
              pvt.second.count(),
              pvt.fixType,
              pvt.numSv,
              Kvasir::Units::value(pvt.lat),
              Kvasir::Units::value(pvt.lon),
              Kvasir::Units::value(pvt.hMsl),
              Kvasir::Units::value(pvt.hAcc),
              Kvasir::Units::value(pvt.gSpeed));
        }
    };

    while(true) {
        // A loss the stream counted (an overrun, a framing error, a stalled ring): neither
        // framer may join what came before to what comes after.
        auto const l    = Uart::rxLost();
        auto const lost = l.overruns + l.framing + l.parity + l.breaks + l.stalls;
        if(lost != lossSeen) {
            losses += lost - lossSeen;
            lossSeen = lost;
            nmea.abandon();
            ubx.abandon();
        }
        // Everything the DMA wrote since the last turn, through both framers, in place.
        for(auto s = Uart::readReserve(); !s.empty(); s = Uart::readReserve()) {
            for(auto const b : s) {
                nmea.push(b, onSentence);
                ubx.push(b, onFrame);
            }
            Uart::readCommit(s.size());
        }

        if(!navPvtOn && ask.due() && Uart::txIdle()) { (void)Uart::write(command); }

        if(status.due()) {
            UC_LOG_I(
              "{} sentences ({} bad, {} other types), {} UBX frames ({} bad), {} NAV-PVT, "
              "{} losses, NAV-PVT {}",
              nmea.sentences,
              nmea.bad(),
              others,
              ubx.frames,
              ubx.bad(),
              navPvts,
              losses,
              navPvtOn ? std::string_view{"on"} : std::string_view{"not acknowledged"});
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
