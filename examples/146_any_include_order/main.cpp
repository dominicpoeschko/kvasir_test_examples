// 146_any_include_order: the headers of an image in any order. uc_log/uc_log.hpp reads the image's config header
// (common/kvasir_config.hpp, named by CONFIG_HEADER in CMakeLists.txt and passed as UC_LOG_CONFIG_HEADER) before
// anything else, and that header holds the log backend and a complete log clock - so this TU includes a driver from
// kvasir_devices, the health supervisor, uc_log and the chip first and "Board.hpp" last, and logs from a function
// defined before the chip is included. It judges itself: ORDER|DONE|ok=..|fail=..
// the board last
// What it shows
//   - the config header: ComBackend<Tag::User> and LogClock<Tag::User> specialised in ONE header that the image's
//     build names (target_configure_kvasir CONFIG_HEADER; src/kvasir_config.hpp is the default), complete, read
//     first by every TU that logs - no "include this first" block in front of the chip
//   - a log line in a function defined before chip/chip.hpp and Board.hpp: the backend and the clock are already
//     there (it reaches the RTT ring the config header names)
//   - what the config header said: the log clock's tick rate and the RTT ring size, logged from its own constants
//   - the RP chip headers still read the chip variant (Chip::part) the board header states, which the config header
//     includes: a chip header as the very FIRST include of a TU fails until the chip states it itself; any header that
//     reaches uc_log.hpp first (every driver that logs) is fine
#include <chrono>
#include <cstdint>
#include <kvasir/Devices/I2C/Controller/LineRecovery.hpp>
#include <kvasir/Devices/SPI/QueueCore.hpp>
#include <kvasir/Health/Health.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <ratio>
#include <string_view>
#include <type_traits>
#include <uc_log/uc_log.hpp>

namespace {
// defined before the chip and the board are included: the log backend and the clock come from the config header
void earlyLine(std::uint32_t n) {
    UC_LOG_I("ORDER|EARLY|a log line from before chip.hpp and Board.hpp, n={}", n);
}

using LogTicks = decltype(uc_log::LogClock<uc_log::Tag::User>::now())::period;
}   // namespace

#include <chip/chip.hpp>
// the board last
#include "Board.hpp"

using Clock   = HW::SystickClock;
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

// the alias of every firmware names the same type the config header specialised
static_assert(std::is_same_v<HW::ComBackend,
                             uc_log::ComBackend<uc_log::Tag::User>>);
// the log clock is the config header's: SysTick at the core clock (HW::clockSpeedValue, also from the config header)
static_assert(std::is_base_of_v<HW::SystickClock,
                                uc_log::LogClock<uc_log::Tag::User>>);

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("ORDER|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "146_any_include_order: the config header holds the log backend and the log clock; the "
      "headers in any "
      "order");
    UC_LOG_I("ORDER|CONFIG|log clock {}/{} s a tick|rtt ring {} bytes",
             static_cast<std::uint32_t>(LogTicks::num),
             static_cast<std::uint32_t>(LogTicks::den),
             static_cast<std::uint32_t>(uc_log::rttBufferSize));

    earlyLine(1);
    judge(LogTicks::num == 1 && LogTicks::den == HW::clockSpeedValue,
          "log clock ticks at the core clock");

    auto const before = uc_log::LogClock<uc_log::Tag::User>::now();
    auto const until  = Clock::now() + std::chrono::milliseconds{2};
    while(Clock::now() < until) {}
    judge(uc_log::LogClock<uc_log::Tag::User>::now() > before, "the log clock advances");

    UC_LOG_I("ORDER|DONE|ok={}|fail={}", ok, fail);
    // asm volatile: a side effect, or the loop may be assumed to end - and its only exit is the guard's panic
    while(true) {
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
        asm volatile("" ::: "memory");
    }
}

template struct Kvasir::Startup::Start<Startup>;
