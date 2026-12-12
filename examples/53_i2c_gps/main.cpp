// 53_i2c_gps: a PA1010D GNSS module over I2C. The device engine reads its NMEA stream in
// 32-byte chunks; the loop assembles sentences and logs the fix, the position and the
// satellites from GGA and the speed and date from RMC, once a second each.
// pico-examples' i2c/pa1010d_i2c.
//
// What it shows
//   - Chips::Pa1010d<> (kvasir_devices/.../I2C/chips/Pa1010d.hpp): a chip that is a byte
//     stream, not a register file; the read group is a bare 32-byte receive every 50 ms,
//     and the Command write group sends a PMTK sentence (checksum computed at compile
//     time), with an Initial one that restricts the output to RMC and GGA
//   - Chips::Nmea: framing and checksums over the chunks, field(n) over a sentence; the
//     field numbers of GGA and RMC are enumerators here, not literals in the log calls
//   - what an unfixed receiver looks like: empty fields, fix quality 0, and the time
//     arriving before the position
//   - the bus as HW::I2cBus with 80 bytes of callback storage (common/Buses.hpp): the
//     Command write is one long transaction
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Pa1010d.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock, 400'000, 4, 80>;

namespace Chips = Kvasir::I2C::Chips;
using Gps       = Kvasir::I2C::Device<I2c, Clock, Chips::Pa1010d<>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace {
// The fields of the two sentences the receiver is told to send, by position after the
// type (field 0). $GNGGA,time,lat,N,lon,E,quality,sats,hdop,alt,M,...
enum class Gga : std::size_t {
    time = 1,
    latitude,
    latitudeHemisphere,
    longitude,
    longitudeHemisphere,
    quality,
    satellites,
    hdop,
    altitude
};

// $GNRMC,time,status,lat,N,lon,E,speed,course,date,...
enum class Rmc : std::size_t {
    time = 1,
    status,
    latitude,
    latitudeHemisphere,
    longitude,
    longitudeHemisphere,
    speed,
    course,
    date
};

// The string_view a field() returns points into the Nmea's own line buffer, which the next
// chunk overwrites: it is valid inside the sentence callback and nowhere else. Anything
// that has to outlive the callback is copied there.
template<typename Field>
std::string_view field(Chips::Nmea const& n,
                       Field              f) {
    return n.field(std::to_underlying(f));
}

std::string_view orDash(std::string_view f) { return f.empty() ? std::string_view{"-"} : f; }

constexpr auto statusPeriod = 10s;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("53_i2c_gps: {} at {:#04x} on I2C{}, {}-byte chunks every {}",
             Gps::Chip::name,
             Gps::address,
             HW::Board::i2cInstance,
             Chips::Pa1010d<>::chunkBytes,
             Chips::Pa1010d<>::Stream::period);

    Gps gps{};

    Chips::Nmea      nmea{};
    HW::Every<Clock> status{statusPeriod, Clock::now() + statusPeriod};
    std::uint32_t    others = 0;

    while(true) {
        I2c::turn();
        gps.turn();

        if(gps.fresh()) {
            // A chunk may hold the end of one sentence and the start of the next; feed()
            // runs the callback once per sentence that completes inside it. The fields are
            // views into nmea's buffer (see field() above): logged here, kept nowhere.
            nmea.feed(gps.latest().chars, [&](Chips::Nmea const& n) {
                if(n.is("GGA")) {
                    auto const quality = field(n, Gga::quality);
                    bool const fixed   = !quality.empty() && quality != "0";
                    if(fixed) {
                        apply(set(HW::Pin::led{}));
                    } else {
                        apply(clear(HW::Pin::led{}));
                    }
                    UC_LOG_I("GGA {} UTC: fix {}, {} {} {} {}, {} satellites, altitude {} m",
                             orDash(field(n, Gga::time)),
                             fixed ? std::string_view{"yes"} : std::string_view{"no"},
                             orDash(field(n, Gga::latitude)),
                             orDash(field(n, Gga::latitudeHemisphere)),
                             orDash(field(n, Gga::longitude)),
                             orDash(field(n, Gga::longitudeHemisphere)),
                             orDash(field(n, Gga::satellites)),
                             orDash(field(n, Gga::altitude)));
                } else if(n.is("RMC")) {
                    UC_LOG_I("RMC {} UTC, date {}: status {}, {} knots, course {}",
                             orDash(field(n, Rmc::time)),
                             orDash(field(n, Rmc::date)),
                             orDash(field(n, Rmc::status)),
                             orDash(field(n, Rmc::speed)),
                             orDash(field(n, Rmc::course)));
                } else {
                    ++others;
                }
            });
        }

        if(status.due()) {
            UC_LOG_I("{} sentences, {} bad checksums, {} other types; {}, {} chunk reads",
                     nmea.sentences,
                     nmea.badChecksum,
                     others,
                     gps.link(),
                     gps.samples());
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
