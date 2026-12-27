// 233_i2c_internal_pullup: the RP2350's internal pull-ups on SDA and SCL, for a bus that has none of its own.
//
// What it shows
//   - `internalPullUps = true` in the I2C driver's config: the driver sets the pins up with the pads' pull-ups on and
//     keeps them through a bus recovery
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

namespace {
// The board's I2C header at 100 kHz (slow: a weak pull-up makes slow edges), with the internal pull-ups on.
struct I2cConfig : HW::I2cConfig<100'000> {
    static constexpr bool internalPullUps = true;
};
}   // namespace

using I2c = Kvasir::I2C::I2CBehaviorQueued<I2cConfig, Clock, 4, 16>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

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
