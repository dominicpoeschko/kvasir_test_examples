// 121_own_probe: an image whose flash and log targets reach a J-Link of their own, not the one the build tree
// names. Nothing in the firmware is special - the feature is the build's: target_configure_kvasir(<target>
// JLINK_PROBE <nickname or serial> | JLINK_IP <address>) in Kvasir_SDK cmake/util.cmake, here through
// add_example(121_own_probe JLINK_PROBE ... JLINK_IP ...) and the cache variables EXAMPLES_OWN_JLINK /
// EXAMPLES_OWN_JLINK_IP of test_examples' CMakeLists.txt (both empty: the tree's probe).
//
// What it shows
//   - one tree, several boards, each on its own probe: the target's KVASIR_JLINK_PROBE / KVASIR_JLINK_IP
//     properties win over the JLINK_PROBE / JLINK_IP cache variables in its `flash_<target>` script, its
//     `log_<target>` printer command and kvasir_bench.py (which reads the log command)
//   - JLINK_PROBE alone is a USB probe even in a tree whose JLINK_IP names a network J-Link
//   - CMakeLists.txt checks at configure time that every variant carries the example's J-Link and that a
//     neighbour (01_blink) does not
//   - the firmware: the boot report and a heartbeat line a second, so the log through that probe is seen live
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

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
    UC_LOG_I("121_own_probe: flashed and logged through the J-Link this target names");

    HW::Every<Clock> beat{1s};
    std::uint32_t    n = 0;
    while(true) {
        if(beat.due()) {
            apply(toggle(HW::Pin::led{}));
            UC_LOG_I("OWNPROBE|BEAT|{}", ++n);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
