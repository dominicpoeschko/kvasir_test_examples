// 151_config_knobs: the one config idiom (kvasir/Util/Config.hpp) - KVASIR_CONFIG_OR for a value knob,
// Kvasir::Config::TypeOr for a type knob, every value member lowerCamel. A small component is instantiated with an empty config and with one that sets every knob; both log
// what they resolved to. The overriding config also sets a real SDK knob, Executor's maxPerTurn. Judges itself:
// CONFIG|DONE|ok=..|fail=..
//
// What it shows
//   - KVASIR_CONFIG_OR(Config, member, fallback): the member if the config has it, else the fallback; evaluated at
//     compile time (consteval), so a member that is not a constant expression does not compile
//   - durations: probed as they are, converted at the use (duration_cast)
//   - ::Kvasir::Config::TypeOr<Config, Default, MemberAlias>: a type member or a default type
//   - the same idiom in the SDK: Kvasir::Executor's maxPerTurn and stats
#include "Board.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/Executor.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Config.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
/// The default of the type knob.
struct Plain {
    static constexpr std::string_view name = "plain";
};

struct Fancy {
    static constexpr std::string_view name = "fancy";
};

/// A component with three knobs, the way a driver reads them.
template<typename Config>
struct Blinker {
    template<typename C>
    using StyleOf = typename C::Style;

    static constexpr std::chrono::milliseconds period
      = std::chrono::duration_cast<std::chrono::milliseconds>(
        KVASIR_CONFIG_OR(Config, period, 500ms));
    static constexpr std::uint8_t repeats
      = std::uint8_t{KVASIR_CONFIG_OR(Config, repeats, std::uint8_t{3})};
    using Style = ::Kvasir::Config::TypeOr<Config, Plain, StyleOf>;
};

struct Empty {};

struct Tuned {
    static constexpr auto         period  = 2s;
    static constexpr std::uint8_t repeats = 7;
    using Style                           = Fancy;
    // a real SDK knob, read by the same idiom (Executor.hpp)
    static constexpr std::uint32_t maxPerTurn = 3;
    static constexpr bool          stats      = false;
    using Clock                               = HW::SystickClock;
};

using Default = Blinker<Empty>;
using Set     = Blinker<Tuned>;
using Exec    = Kvasir::Executor<Tuned>;

static_assert(Default::period == 500ms && Default::repeats == 3
              && std::is_same_v<Default::Style,
                                Plain>);
static_assert(Set::period == 2s && Set::repeats == 7
              && std::is_same_v<Set::Style,
                                Fancy>);
static_assert(Exec::maxPerTurn == 3 && !Exec::withStats,
              "Executor reads its knobs the same way");

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("CONFIG|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

template<typename B>
void report(std::string_view config) {
    UC_LOG_I("CONFIG|{}: period {} ms, repeats {}, style {}",
             config,
             static_cast<std::uint32_t>(B::period.count()),
             B::repeats,
             B::Style::name);
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I("151_config_knobs: KVASIR_CONFIG_OR, Config::TypeOr");
    report<Default>("empty config");
    report<Set>("tuned config");
    UC_LOG_I("CONFIG|executor: maxPerTurn {}, stats {}", Exec::maxPerTurn, Exec::withStats);
    judge(Default::period == 500ms && Default::repeats == 3 && Default::Style::name == "plain",
          "an empty config takes every default");
    judge(Set::period == 2s && Set::repeats == 7 && Set::Style::name == "fancy",
          "a config that sets them wins");
    judge(Exec::maxPerTurn == 3 && !Exec::withStats, "the SDK's own knobs, the same way");
    UC_LOG_I("CONFIG|DONE|ok={}|fail={}", ok, fail);

    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
