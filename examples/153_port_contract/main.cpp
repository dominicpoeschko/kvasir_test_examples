// 153_port_contract: what the port contract (Kvasir_SDK kvasir/Port/) says about this build.
// Judges itself: PORT|DONE|ok=..|fail=..
//
// What it shows
//   - Port/Capabilities.hpp: the KVASIR_CORE_* macros the SDK derives from the compiler, logged; core/Features.hpp
//     (included here) asserts at compile time that the core package agrees
//   - PM::resetKind(): the chip's reset kind, by name (Port/ResetKind.hpp), next to the boot report's reset cause
//   - Nvic::InterruptOffsetTraits<Kvasir::Tag::User>: the chip's interrupt range (Port/Interrupts.hpp), and that it is the core's
//     exception rules plus the chip's end (Core::InterruptRules)
//   - Port::checkCore0<>: the check every Start<> runs, here called directly for this Startup
//   - a heartbeat line every second
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <core/Features.hpp>
#include <cstdint>
#include <kvasir/Port/Capabilities.hpp>
#include <kvasir/Port/Check.hpp>
#include <kvasir/StartUp/StartUp.hpp>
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
using Traits = Kvasir::Nvic::InterruptOffsetTraits<Kvasir::Tag::User>;

constexpr std::string_view nameOf(Kvasir::ResetKind k) {
    switch(k) {
    case Kvasir::ResetKind::powerOn:         return "powerOn";
    case Kvasir::ResetKind::brownOut:        return "brownOut";
    case Kvasir::ResetKind::external:        return "external";
    case Kvasir::ResetKind::watchdogTimeout: return "watchdogTimeout";
    case Kvasir::ResetKind::watchdogForced:  return "watchdogForced";
    case Kvasir::ResetKind::softwareRequest: return "softwareRequest";
    case Kvasir::ResetKind::debugger:        return "debugger";
    case Kvasir::ResetKind::unknown:         return "unknown";
    case Kvasir::ResetKind::lowPower:        return "lowPower";
    }
    return "?";
}

// the check Start<> runs, for this Startup (a compile-time fact; logged as a check)
constexpr bool portComplete
  = Kvasir::Port::checkCore0<Startup,
                             decltype(Kvasir::Startup::Core::cleanCore()),
                             decltype(Kvasir::Nvic::clearAllEnablesAndPending())>();

std::uint32_t ok{};
std::uint32_t fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("PORT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    UC_LOG_I(
      "PORT|CAPABILITIES|armv6m={}|armv7em={}|armv8mMain={}|cycleCounter={}|debugenRead={}|"
      "stackLimits={}|"
      "faultStatus={}",
      KVASIR_CORE_ARMV6M,
      KVASIR_CORE_ARMV7EM,
      KVASIR_CORE_ARMV8M_MAIN,
      KVASIR_CORE_HAS_CYCLE_COUNTER,
      KVASIR_CORE_HAS_DEBUGEN_READ,
      KVASIR_CORE_HAS_STACK_LIMITS,
      KVASIR_CORE_HAS_FAULT_STATUS);
    UC_LOG_I("PORT|RESETKIND|{}", nameOf(Kvasir::PM::resetKind()));
    UC_LOG_I("PORT|INTERRUPTS|begin={}|end={}|disabled={}",
             Traits::begin,
             Traits::end,
             Traits::disabled.size());

    judge(portComplete, "Port::checkCore0 holds for this Startup");
    judge(Traits::begin == Kvasir::CoreInterrupts::nonMaskableInt.value,
          "the interrupt range begins at NMI");
    judge(Traits::end > 0, "the chip has device interrupts");
    judge(std::is_same_v<decltype(Kvasir::PM::resetKind()), Kvasir::ResetKind>,
          "PM::resetKind() is the chip's, not the fallback");

    UC_LOG_I("PORT|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> heartbeat{1s};
    HW::Every<Clock> blink{500ms};
    std::uint32_t    beats{};
    while(true) {
        if(heartbeat.due()) { UC_LOG_I("PORT|HEARTBEAT|{}", ++beats); }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
