// 174_log_switches: the logging switches as the build sets them. The image is built with
// `add_example(174_log_switches LOG_REFLECTED_STRUCTS OFF)`: its log variants have no aglio/glaze formatter, its
// release variant parses no formatter at all. It logs what does not need aglio - plain values, an enum by name, a
// register and its flags, a metric, a struct field by field - one round every second.
//
// What it shows
//   - the switches are image-level definitions, set by CMake for every TU alike (never in a header or per TU):
//       USE_UC_LOG, KVASIR_LOG_FORMATTERS (the libraries' formatters), UC_LOG_USE_AGLIO (LOG_REFLECTED_STRUCTS)
//       from Kvasir_SDK/cmake/util.cmake; REMOTE_FMT_USE_ENCHANTUM / _STYLED from remote_fmt's CMakeLists;
//       REMOTE_FMT_USE_MP_UNITS from kvasir::log_units (linked by kvasir::devices)
//   - a release TU reads only uc_log's macro front end: no remote_fmt, fmt, glaze, enchantum, mp-units (checked
//     below at compile time), and its log call sites still name their arguments
//   - with LOG_REFLECTED_STRUCTS OFF a reflectable struct is logged by its fields; `UC_LOG_I("{}", sample)` would not
//     compile ("implicit instantiation of undefined template remote_fmt::formatter<Sample>")
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <core_peripherals/SYSTICK.hpp>
#include <cstdint>
#include <kvasir/Register/RegisterFmt.hpp>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

// The release variant (no USE_UC_LOG) parses no formatter: remote_fmt.hpp brings REMOTE_FMT_LIFETIMEBOUND, and the
// library formatters' guard is set only with the log.
#if !defined(USE_UC_LOG) && defined(REMOTE_FMT_LIFETIMEBOUND)
    #error "a release TU reached remote_fmt.hpp"
#endif
#if !defined(USE_UC_LOG) && defined(KVASIR_LOG_FORMATTERS)
    #error "KVASIR_LOG_FORMATTERS without the log"
#endif

// The log variants: the values this image's build sets (LOG_REFLECTED_STRUCTS OFF; the cross build's formatter sets;
// mp-units through kvasir::devices).
#ifdef USE_UC_LOG
static_assert(UC_LOG_USE_AGLIO == 0,
              "add_example(174_log_switches LOG_REFLECTED_STRUCTS OFF)");
static_assert(KVASIR_LOG_FORMATTERS == 1);
static_assert(REMOTE_FMT_USE_ENCHANTUM == 1 && REMOTE_FMT_USE_STYLED == 1);
static_assert(REMOTE_FMT_USE_MP_UNITS == 1,
              "kvasir::log_units comes with kvasir::devices");
#endif

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
enum class Phase : std::uint8_t { idle, measuring, reporting };

// Reflectable (an aggregate), but this image has no formatter for it: logged field by field.
struct Sample {
    std::uint32_t round;
    std::int32_t  offset;
};

constexpr auto period = 1s;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("174_log_switches: LOG_REFLECTED_STRUCTS OFF (no aglio formatter), a round every {}",
             period);

    using Csr = Kvasir::Peripheral::SYSTICK::Registers<>::CSR;
    UC_LOG_I("log switches: the SysTick control flags: {}",
             Kvasir::Register::Flags<Csr>{static_cast<Csr::Addr::RegType>(
               apply(read(Csr::FULLREGISTER)) & ~Csr::countflag.mask)});

    HW::Every<Clock> tick{period};
    std::uint32_t    round = 0;
    while(true) {
        if(tick.due()) {
            auto const   phase = static_cast<Phase>(round % 3);
            Sample const sample{round, static_cast<std::int32_t>(round) - 5};
            UC_LOG_I("log switches: round {} phase {} sample round {} offset {} {}",
                     round,
                     phase,
                     sample.round,
                     sample.offset,
                     uc_log::metric<"round"_sc, "1"_sc, "log_switches"_sc>(round));
            ++round;
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
