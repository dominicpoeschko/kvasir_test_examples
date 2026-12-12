// 188_two_translation_units: an image of two TUs. main.cpp is the main TU - it alone includes the Startup header
// (here kvasir/StartUp/SecondaryCore.hpp, which brings kvasir/StartUp/StartUp.hpp), and it includes it BEFORE the board
// and chip headers. second.cpp includes the board header and every driver, and links next to it.
//
// What it shows
//   - the one-TU rule: StartUp.hpp (or SecondaryCore.hpp) in the TU with main(), chip/chip.hpp, chip/drivers.hpp and
//     the board header in as many TUs as the image wants (a second TU with StartUp.hpp fails the link:
//     "duplicate symbol: kvasir_StartUp_hpp_is_included_by_two_TUs_of_one_image")
//   - any include order: the SDK's Startup header first, the chip's hooks (FirstInitStep, the RP2040's
//     Port::CrossCoreLock under KVASIR_MULTICORE, ...) after it - they are looked up late (Kvasir_SDK Port/README.md)
//   - the chip's per-image data is one copy: second.cpp sees the RP2350's IMAGE_DEF / the RP2040's .boot2 at the
//     address main.cpp sees
//   - both cores calling the second TU: core 1 and core 0 add to one std::atomic there; on the RP2040 each add is a
//     call into the libatomic stand-in this TU defines, under the cross-core lock - no update is lost
//   - add_example(... EXTRA_SOURCES second.cpp) in test_examples' CMakeLists.txt
//
// The example judges itself: TWO|CHECK|..., TWO|DONE|ok=..|fail=..
// clang-format off: the Startup header first, on purpose (any order works)
#include <kvasir/StartUp/SecondaryCore.hpp>
// clang-format on

#include "Board.hpp"
#include "Periodic.hpp"
#include "second.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string_view>

using namespace std::chrono_literals;

// TIMER0: one counter for the chip, readable from both cores (HWConfigCommon.hpp)
using Clock = HW::TimerClock;

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 1024, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

namespace {
// how many adds each core makes to the second TU's counter
constexpr std::uint32_t addsPerCore = 100'000;
std::atomic<bool>       core1Done{false};
}   // namespace

[[noreturn]] void core1Main();

constexpr auto launchTimeoutMs = 2000;

using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, launchTimeoutMs>,
                                             Core1FaultHandler>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Core1>;

[[noreturn]] void core1Main() {
    UC_LOG_I("TWO|core {} adds {} to the second TU's counter", Kvasir::Sio::cpuId(), addsPerCore);
    Second::addMany(addsPerCore);
    core1Done.store(true, std::memory_order_release);
    while(true) { Kvasir::Core::wfe(); }
}

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void check(bool             holds,
           std::string_view what) {
    (holds ? ok : fail) += 1;
    UC_LOG_I("TWO|CHECK|{}|{}", what, holds ? std::string_view{"ok"} : std::string_view{"FAIL"});
}

std::uintptr_t perImageDataHere() {
#ifdef KVASIR_CHIP_RP2040
    return reinterpret_cast<std::uintptr_t>(Kvasir::Startup::secondStageBootloader.data());
#else
    return reinterpret_cast<std::uintptr_t>(Kvasir::Startup::imageDef.data());
#endif
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("188_two_translation_units: main TU + second.cpp, core 1 running: {}",
             Core1::running());

    // both cores add to the same counter at the same time: core 1 started at launch, core 0 now
    Second::addMany(addsPerCore);
    auto const t0 = Clock::now();
    while(!core1Done.load(std::memory_order_acquire) && Clock::now() - t0 < 2s) {}

    check(Core1::running() && core1Done.load(std::memory_order_acquire),
          "core 1 ran its part in the second TU");
    UC_LOG_I("TWO|counter {} (expected {})", Second::shared(), 2 * addsPerCore);
    check(Second::shared() == 2 * addsPerCore, "no add of the two cores was lost");
    UC_LOG_I("TWO|per-image data at {:#010x} here, {:#010x} in the second TU",
             perImageDataHere(),
             Second::perImageData());
    check(perImageDataHere() == Second::perImageData(), "one copy of the chip's per-image data");

    constexpr auto   period = 500ms;
    HW::Every<Clock> tick{period, Clock::now() + period};
    std::uint32_t    round    = 0;
    bool             roundsOk = true;
    bool             done     = false;

    while(true) {
        if(tick.due()) {
            ++round;
            auto const toggles = Second::toggleLed();
            roundsOk = roundsOk && toggles == round && Second::logRound(round) == (3 * round) + 1;
            if(round == 4 && !done) {
                done = true;
                check(roundsOk,
                      "four rounds through the second TU (LED toggles, its log line, its answer)");
                UC_LOG_I("TWO|DONE|ok={}|fail={}", ok, fail);
            }
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
