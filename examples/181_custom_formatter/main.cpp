// 181_custom_formatter: an application's own types with remote_fmt formatters of their own - the formatter-author API
// (remote_fmt README "Writing a formatter"). Four types, one way each, logged once a second with changing values; the
// descriptors are compile-time facts (static_asserts), the text is what the printer renders from the catalog.
//
// What it shows
//   - a declared sub format: `descriptor()` returns remote_fmt::subFormatDescriptor<Args...>(fmt), `format` writes
//     exactly those arguments with printer.formatArguments(...) - only the two numbers travel (App::Point)
//   - a type entry: typeDescriptor<Text>() as the descriptor, so the sub format's text travels once per image (the catalog's "Types"), the call sites name its key (App::Pose, which nests a Point)
//   - "the same as U": descriptorOf<std::string_view>() and printer.value(x) - a wrapper that is a string on the wire
//     (App::Label)
//   - `*` (no descriptor): `format` writes through format_to(printer.out(), fmt, args...), and the shape may depend on
//     the value - one sub format string or another, each with its own id (App::Reading)
//   - the release variant parses no formatter: they are written under USE_UC_LOG, the types exist in every variant
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace App {
// a position in millimetres
struct Point {
    std::int16_t x;
    std::int16_t y;
};

// where a robot is and where it is heading: a Point inside
struct Pose {
    Point         at;
    std::uint16_t headingDeg;
    std::uint8_t  speedPercent;
};

// a name that is a string on the wire
struct Label {
    std::string_view text;
};

// a measurement that may be missing: logged differently either way
struct Reading {
    bool         valid;
    std::int32_t millivolt;
};
}   // namespace App

#ifdef USE_UC_LOG
using namespace sc::literals;   // "..."_sc: a format string as a type (string_constant)

// (1) a declared sub format: the format string lives in the descriptor (in the call site's catalog string), only the
// arguments go out
template<>
struct remote_fmt::formatter<App::Point> {
    static consteval auto descriptor() {
        return remote_fmt::subFormatDescriptor<std::int16_t, std::int16_t>("({} mm, {} mm)"_sc);
    }

    template<typename Printer>
    constexpr void format(App::Point const& p,
                          Printer&          printer) const {
        printer.formatArguments(p.x, p.y);   // exactly what descriptor() names, in its order
    }
};

// (2) a type entry: the same kind of descriptor, but as an entry of the catalog's "Types" - every call site that logs
// a Pose names its 64-bit key, the text travels once per image
template<>
struct remote_fmt::formatter<App::Pose> {
    using Text = decltype(remote_fmt::subFormatDescriptor<App::Point, std::uint16_t, std::uint8_t>(
      "pose {} heading {} deg at {} %"_sc));

    static consteval auto descriptor() { return remote_fmt::typeDescriptor<Text>(); }

    template<typename Printer>
    constexpr void format(App::Pose const& p,
                          Printer&         printer) const {
        printer.formatArguments(p.at, p.headingDeg, p.speedPercent);
    }
};

// (3) the same as another type: a string_view's descriptor, the value written through its formatter
template<>
struct remote_fmt::formatter<App::Label> {
    static consteval auto descriptor() { return remote_fmt::descriptorOf<std::string_view>(); }

    template<typename Printer>
    constexpr void format(App::Label const& l,
                          Printer&          printer) const {
        printer.value(l.text);
    }
};

// (4) no descriptor (`*`): the formatter chooses its sub format string at run time; each goes out as its own id
template<>
struct remote_fmt::formatter<App::Reading> {
    template<typename Printer>
    constexpr auto format(App::Reading const& r,
                          Printer&            printer) const {
        if(r.valid) { return format_to(printer.out(), "{} mV"_sc, r.millivolt); }
        return format_to(printer.out(), "no reading"_sc);
    }
};

// What the four declare (remote_fmt README "Descriptors"): `F<n>:<fmt><k>:<D>...` a declared sub format, `#<16 hex>`
// a type entry's key (the catalog is on in every log variant), `s` a string, `*` self-described.
static_assert(std::string_view{remote_fmt::descriptorOf<App::Point>()}
              == "F14:({} mm, {} mm)2:i2i2");
static_assert(std::string_view{remote_fmt::descriptorOf<App::Pose>()}.starts_with('#'));
static_assert(std::string_view{remote_fmt::descriptorOf<App::Pose>()}.size() == 17);
static_assert(std::string_view{remote_fmt::descriptorOf<App::Label>()} == "s");
static_assert(std::string_view{remote_fmt::descriptorOf<App::Reading>()} == "*");
// the type entry's text: a sub format whose first argument is the Point's own sub format
static_assert(std::string_view{remote_fmt::formatter<App::Pose>::Text{}}
              == "F30:pose {} heading {} deg at {} %3:F14:({} mm, {} mm)2:i2i2u2u1");
#endif

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I("181_custom_formatter: four types with formatters of their own, logged every {}", 1s);

    HW::Every<Clock> tick{1s};
    std::uint32_t    round = 0;
    while(true) {
        if(tick.due()) {
            apply(toggle(HW::Pin::led{}));
            round                = round + 1;
            auto const         r = static_cast<std::int16_t>(round);
            App::Point const   p{static_cast<std::int16_t>(10 * r),
                                 static_cast<std::int16_t>(-5 * r)};
            App::Pose const    pose{p,
                                    static_cast<std::uint16_t>((round * 45U) % 360U),
                                    static_cast<std::uint8_t>((round * 7U) % 101U)};
            App::Reading const reading{round % 3U != 0U, static_cast<std::int32_t>(3300 - 100 * r)};

            UC_LOG_I("FMT|{}|point {}", round, p);
            UC_LOG_I("FMT|{}|{}", round, pose);
            UC_LOG_I("FMT|{}|label {}", round, App::Label{round % 2U != 0U ? "odd" : "even"});
            UC_LOG_I("FMT|{}|reading {}", round, reading);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
