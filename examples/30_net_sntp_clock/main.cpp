// 30_net_sntp_clock: a wall clock. The host services fetch the time from pool.ntp.org over
// SNTP; the board keeps it on its own clock, logs it every second and shows it on the OLED
// if one is attached. pico-examples' ntp_client, with a display.
//
// What it shows
//   - SNTP from Node's host services: the time server is resolved by name once DHCP has
//     handed over a resolver, queried, and re-queried on its poll interval; the sample is
//     an offset, not a clock set: the stack never steps a clock. The offset is RFC 4330's
//     (the round trip halved out), adopted once per new sample
//   - keeping wall time from a boot-relative clock and an offset: a std::chrono::sys_time,
//     which <chrono>'s calendar types turn into a civil date and time (year_month_day,
//     hh_mm_ss) at compile time or at run time, with no calendar arithmetic of our own
//   - the OLED (common/Oled.hpp) next to the network: two drivers on one loop, each with
//     its own turn(); HW::startNode, HW::LinkWatcher and LinkLed (HW::LedPinConfig)
//     as in 26_net_hello
#include "Buses.hpp"
#include "Net.hpp"
#include "Oled.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <optional>

using namespace std::chrono_literals;

using I2c  = HW::I2cBus<Clock>;
using Oled = HW::Oled<I2c, Clock>;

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
                                         I2c,
                                         Eth>;

namespace {
// The panel keeps a reference to the device rather than naming it, so the device is a local
// in main() like any other object; the frame is drawn straight into its page RAM.
using OledDisplay = HW::OledDisplay<Oled>;
using Sans        = HW::Sans;

// Unix time is a time_point of std::chrono::system_clock - that clock's epoch *is* Unix
// time - so a sample from the stack becomes a sys_time here and the calendar comes from
// <chrono>: floor<days>() splits off the date, year_month_day names it, hh_mm_ss splits the
// rest. libc++ ships all of it constexpr and without a time zone database (UTC only).
using UnixTime = std::chrono::sys_time<std::chrono::milliseconds>;

struct Civil {
    std::chrono::year_month_day                 date;
    std::chrono::hh_mm_ss<std::chrono::seconds> time;
};

constexpr Civil civil(UnixTime t) {
    auto const seconds = std::chrono::floor<std::chrono::seconds>(t);
    auto const day     = std::chrono::floor<std::chrono::days>(seconds);
    return {.date = std::chrono::year_month_day{day},
            .time = std::chrono::hh_mm_ss<std::chrono::seconds>{seconds - day}};
}

// The epoch, and the billionth second (2001-09-09 01:46:40 UTC), as build-time checks.
static_assert(civil(UnixTime{0ms}).date == 1970y / std::chrono::January / 1);
static_assert(civil(UnixTime{1'000'000'000'000ms}).date == 2001y / std::chrono::September / 9);
static_assert(civil(UnixTime{1'000'000'000'000ms}).time.hours() == 1h
              && civil(UnixTime{1'000'000'000'000ms}).time.minutes() == 46min
              && civil(UnixTime{1'000'000'000'000ms}).time.seconds() == 40s);

/// The wall clock: the SNTP offset applied to the board's own clock. The offset is the
/// sample's offset - RFC 4330's, what to add to the local clock to match the server,
/// with the round trip halved out - so the same figure is adopted here and logged. The
/// sample's times are durations and time_points already, and the sum is a system_clock
/// time_point, not a bare count.
struct WallClock {
    std::optional<std::chrono::milliseconds> offset;   // server - local, once known

    [[nodiscard]] std::optional<UnixTime> unixTime(Clock::time_point now) const {
        if(!offset) { return std::nullopt; }
        return UnixTime{
          std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) + *offset};
    }
};

// How often the clock is logged and drawn, and how often the stack is asked for a sample:
// its poll interval is minutes, so once a second is plenty.
constexpr auto tick = 1s;

template<typename L>
void pushTwoDigits(L&  line,
                   int v) {
    if(v < 10) { line.push(Sans::lit<"0">); }
    line.pushInt(v);
}

template<typename C>
void page(C&                      c,
          std::optional<UnixTime> unixTime,
          bool                    ready) {
    auto const on  = gfx::Mono::lit();
    auto const off = gfx::Mono::unlit();
    c.clear(off);
    if(!unixTime) {
        gfx::Text::draw(c,
                        {C::width / 2, C::height / 2},
                        ready ? Sans::lit<"waiting for SNTP"> : Sans::lit<"no network">,
                        on,
                        gfx::Anchor::centre());
        return;
    }
    auto const t = civil(*unixTime);

    Sans::Line time{};
    pushTwoDigits(time, static_cast<int>(t.time.hours().count()));
    time.push(Sans::lit<":">);
    pushTwoDigits(time, static_cast<int>(t.time.minutes().count()));
    time.push(Sans::lit<":">);
    pushTwoDigits(time, static_cast<int>(t.time.seconds().count()));
    time.push(Sans::lit<" UTC">);
    gfx::Text::draw(c, {C::width / 2, 1}, time, on, gfx::Anchor::top());

    Sans::Line date{};
    date.pushInt(static_cast<int>(t.date.year()));
    date.push(Sans::lit<"-">);
    pushTwoDigits(date, static_cast<int>(static_cast<unsigned>(t.date.month())));
    date.push(Sans::lit<"-">);
    pushTwoDigits(date, static_cast<int>(static_cast<unsigned>(t.date.day())));
    gfx::Text::draw(c, {C::width / 2, C::height - 1}, date, on, gfx::Anchor::bottom());
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("30_net_sntp_clock: time from {} on the OLED, a line every {}",
             std::string_view{"pool.ntp.org"},
             tick);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = NetCfg::hostname},
                                                             HW::harvestEntropy()};
    Eth&                                                eth = HW::startNode(node);

    LinkLed<Eth, Clock>       led{eth};
    Kvasir::Net::ServiceGroup group{node, led};

    Oled                                              oled{};
    gfx::MonoFrame<OledDisplay, gfx::MonoCrispTraits> renderer{OledDisplay{oled}};
    WallClock                                         wall{};

    HW::LinkWatcher<Eth> link{};
    HW::Every<Clock>     second{tick};
    // `local` of the sample adopted: our clock when its reply arrived
    std::optional<Kvasir::Net::HostTime<std::chrono::milliseconds>> sampleSeen{};
    std::optional<std::chrono::sys_seconds> lastLogged{};   // the second the last line showed

    while(true) {
        auto const polled = group.poll();
        I2c::turn();
        oled.turn();

        link.onTick(polled, eth);

        if(second.due(polled.now)) {
            // A new sample refines the offset (the poll interval is the stack's; the first
            // one arrives a few seconds after the address). New means its `local` moved:
            // the same sample read again is not a change, whatever its jitter would say.
            if(auto const sample = node.host().sntp().last(); sample && sample->local != sampleSeen)
            {
                sampleSeen  = sample->local;
                wall.offset = sample->offset;
                UC_LOG_I("sntp: offset {} (stratum {}, round trip {})",
                         *wall.offset,
                         sample->stratum,
                         sample->roundTrip);
            }

            auto const unixTime = wall.unixTime(polled.now);
            if(unixTime) {
                // One line per wall-clock second: the loop's second and the world's are
                // not aligned, so the same second can come round twice.
                auto const second_ = std::chrono::floor<std::chrono::seconds>(*unixTime);
                if(lastLogged != second_) {
                    lastLogged   = second_;
                    auto const t = civil(*unixTime);
                    UC_LOG_I("{}-{:02}-{:02} {:02}:{:02}:{:02} UTC",
                             static_cast<int>(t.date.year()),
                             static_cast<unsigned>(t.date.month()),
                             static_cast<unsigned>(t.date.day()),
                             t.time.hours().count(),
                             t.time.minutes().count(),
                             t.time.seconds().count());
                }
            }
            (void)renderer.frame([&](auto& c) { page(c, unixTime, polled.ready); });
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
