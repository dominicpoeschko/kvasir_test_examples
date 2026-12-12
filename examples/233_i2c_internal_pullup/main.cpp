// 233_i2c_internal_pullup: the RP2350's internal pull-ups on SDA and SCL, for a bus that has none of its own.
//
// What it shows
//   - the I2C driver configures its two pins without a pull; the pad's PUE bit switches the internal one on
//     (RP2350 datasheet 12.2.1.3: "pull-up enabled")
//   - where to set it: in initStepPeripheryConfig, the Startup step after the one the driver sets its pins up in
//   - and once a loop turn after I2c::turn(): the driver's bus recovery sets the pins up again, without the pull
//
// The internal pull-ups are weak (32..86 kOhm at 3.3 V, RP2350 datasheet, Digital IO characteristics): good for short
// wires on the bench at a low rate, no replacement for real ones.
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <kvasir/Devices/I2C/Scanner.hpp>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock, 100'000>;   // slow: a weak pull-up makes slow edges

namespace {
template<typename Pin>
using Pad = Kvasir::Peripheral::PADS_BANK0::Registers<>::GPIO<Kvasir::Io::pinNumber(Pin{})>::PAD;

constexpr auto enablePullUps = list(set(Pad<HW::Pin::sda>::pue), set(Pad<HW::Pin::scl>::pue));

struct I2cPullUps {
    static constexpr auto initStepPeripheryConfig = enablePullUps;
};
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c,
                                         I2cPullUps>;

int main() {
    HW::logBoardBanner();
    UC_LOG_I("233_i2c_internal_pullup: I2C{} on GPIO{} (SDA) / GPIO{} (SCL), internal pull-ups on",
             HW::Board::i2cInstance,
             Kvasir::Io::pinNumber(HW::Pin::sda{}),
             Kvasir::Io::pinNumber(HW::Pin::scl{}));

    // Any I2C traffic would do: without a pull-up every address is a bus fault, with one it is a NAK or a device.
    Kvasir::I2C::Scanner<I2c, Clock> scan{};
    HW::Every<Clock>                 rescan{5s};
    scan.start();

    while(true) {
        I2c::turn();
        apply(enablePullUps);   // a recovery in turn() has switched them off

        bool const wasScanning = !scan.done();
        scan.turn();
        if(wasScanning && scan.done()) {
            UC_LOG_I("scan #{}: {} device(s), {} bus fault(s)",
                     scan.scans(),
                     scan.count(),
                     scan.faults());
        }
        if(rescan.due()) { scan.start(); }   // ignored while a scan runs

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
