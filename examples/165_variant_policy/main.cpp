// 165_variant_policy: what a build variant decides, read back from the image itself. One line per run with the four
// policy macros target_configure_kvasir(... VARIANT <v>) sets from the variant table (Kvasir_SDK
// cmake/kvasir_variants.cmake), and the log floor the image was built with (uc_log::minLevel).
//
// What it shows
//   - KVASIR_CHECK_LEVEL, KVASIR_DCHECK_LEVEL, KVASIR_SOFT_CHECK_ESCALATE and KVASIR_SELFTEST as the variant's row sets
//     them: debug 2/2/0/1, release_log 2/0/0/0, sanitize 2/2/1/0 (no knob given)
//   - the effective compile-time log floor: uc_log::minLevel, from UC_LOG_MIN_LEVEL when the variant's row sets one
//     (MIN_LOG_LEVEL / _DEBUG / _RELEASE), else uc_log.hpp's default trace - test_examples sets none, so trace
//   - kvasir_executable_variants(... VARIANTS debug release_log sanitize): this example has no release image
//   - the boot report first (Kvasir::Boot::Report<> in the Startup list)
#include "Board.hpp"

#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector>;

namespace {
// uc_log::minLevel is UC_LOG_MIN_LEVEL, or trace when nothing sets it (uc_log.hpp): never "unset"
constexpr std::string_view floorName(uc_log::LogLevel l) {
    switch(l) {
    case uc_log::LogLevel::trace: return "trace";
    case uc_log::LogLevel::debug: return "debug";
    case uc_log::LogLevel::info:  return "info";
    case uc_log::LogLevel::warn:  return "warn";
    case uc_log::LogLevel::error: return "error";
    case uc_log::LogLevel::crit:  return "crit";
    }
    return "?";
}

constexpr std::string_view logFloor = floorName(uc_log::minLevel);
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("VARPOL|check {} dcheck {} escalate {} selftest {} floor {}|DONE",
             KVASIR_CHECK_LEVEL,
             KVASIR_DCHECK_LEVEL,
             KVASIR_SOFT_CHECK_ESCALATE,
             KVASIR_SELFTEST,
             logFloor);
    while(true) {
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
