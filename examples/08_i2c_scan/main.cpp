// 08_i2c_scan: `i2cdetect` for the STEMMA QT connector. Every address from 0x08 to 0x77 gets
// one address-only read; whoever ACKs is logged with what may live there. Repeats every 10 s,
// so a hot-plugged sensor shows up.
//
// What it shows
//   - HW::I2cBus<Clock> (common/Buses.hpp): the chip's queued I2C master on the board's
//     header, an interrupt-driven bus with a request queue, timeouts and stuck-bus recovery
//   - Kvasir::I2C::Scanner<I2c, Clock, Catalogue, Probe, Config> (kvasir_devices
//     I2C/Scanner.hpp): one probe at a time on the queued bus, polled from the loop with
//     turn(); it reports a bus fault apart from a NAK, and gives up on a probe the bus never
//     answers after its Config's probeTimeout (here 100 ms) - counted as a fault, the scan goes
//     on, and the late answer is not taken for the next address's (the probe's answer crosses
//     from the interrupt through an Engine::Pending with a generation)
//   - Kvasir::I2C::Catalogue<Chips...>: what MAY answer at an address, built by the compiler from
//     the chip descriptions' Address/Addresses (scan.hint(a), forEachFound(f)); the drivers then
//     tell which it is
//   - I2c::turn() must run once per loop turn: it owns the timeouts and the recovery
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Devices/I2C/Catalogue.hpp>
#include <kvasir/Devices/I2C/Scanner.hpp>
#include <kvasir/Devices/I2C/chips/Ads1115.hpp>
#include <kvasir/Devices/I2C/chips/Aht20.hpp>
#include <kvasir/Devices/I2C/chips/Bh1750.hpp>
#include <kvasir/Devices/I2C/chips/Mcp9808.hpp>
#include <kvasir/Devices/I2C/chips/Pcf8574.hpp>
#include <kvasir/Devices/I2C/chips/Scd4x.hpp>
#include <kvasir/Devices/I2C/chips/Sht3x.hpp>
#include <kvasir/Devices/I2C/chips/Sht4x.hpp>
#include <kvasir/Devices/I2C/chips/Tmp117.hpp>
#include <kvasir/Devices/I2C/chips/Veml6030.hpp>
#include <kvasir/Devices/I2C/chips/Vl53l1x.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// The board's I2C header at 400 kHz, queue depth 4 (the scan has one request in flight),
// 16 bytes of callback storage: the defaults of HW::I2cBus. The SCL timing is computed from
// the core clock at compile time; the driver configures SDA/SCL open-drain with a weak
// driver, as the bus wants, so they are not in a PinConfig.
using I2c = HW::I2cBus<Clock>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace {
namespace Chips = Kvasir::I2C::Chips;

// Common STEMMA QT / Qwiic breakouts. A Catalogue only names candidates; an address several
// of them share (0x44: SHT4x and SHT3x) lists them all.
using Catalogue = Kvasir::I2C::Catalogue<Chips::Ads1115<>,
                                         Chips::Aht20,
                                         Chips::Bh1750,
                                         Chips::Mcp9808,
                                         Chips::Pcf8574,
                                         Chips::Scd4x,
                                         Chips::Sht3x,
                                         Chips::Sht4x,
                                         Chips::Tmp117,
                                         Chips::Veml6030<>,
                                         Chips::Vl53l1x>;

// The driver times a one-byte transfer out after about 10 ms and then runs its recovery, so
// an answer normally arrives well inside this; one that does not is counted as a fault and
// the scan moves on instead of standing still.
struct ScanConfig : Kvasir::I2C::ScanDefaults {
    static constexpr auto probeTimeout = 100ms;
};

// AddressProbe: what i2cdetect sends, an address-only read of one byte. A device that is there
// ACKs and returns whatever it has; an empty slot NAKs and the controller aborts.
using I2cScan = Kvasir::I2C::Scanner<I2c, Clock, Catalogue, Kvasir::I2C::AddressProbe, ScanConfig>;

constexpr auto rescanValue = 10s;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "08_i2c_scan: I2C{} on GPIO{} (SDA) / GPIO{} (SCL) at {} Hz, {:#04x}..{:#04x} every {}",
      HW::Board::i2cInstance,
      Kvasir::Io::pinNumber(HW::Pin::sda{}),
      Kvasir::Io::pinNumber(HW::Pin::scl{}),
      I2c::baudRate,
      I2cScan::first,
      I2cScan::last,
      rescanValue);

    I2cScan scan{};
    bool    scanning = false;
    // The pause between scans (common/Periodic.hpp); armed with skipTo() when a scan ends,
    // so the next one starts Rescan after that end, not on a schedule the scan's own
    // duration would push behind.
    HW::Every<Clock> rescan{rescanValue};

    while(true) {
        // The bus driver's own housekeeping: timeouts, the post-fault settle time, and the
        // SDA-stuck recovery (clocking SCL until a slave lets go of SDA).
        I2c::turn();

        if(!scanning && (!scan.scanned() || rescan.due())) {
            apply(set(HW::Pin::led{}));
            UC_LOG_I("scan #{} ...", scan.scans() + 1);
            scan.start();   // 0x08..0x77
            scanning = true;
        }

        scan.turn();

        if(scanning && scan.done()) {
            scanning = false;
            apply(clear(HW::Pin::led{}));
            scan.forEachFound([](std::uint8_t address, std::string_view hint) {
                UC_LOG_I("  {:#04x} ACK  {}", address, hint);
            });
            // A bus fault is not a NAK: a timeout, arbitration loss or a stuck line. One dead
            // part on a chain looks exactly like this (the scanner logs each one).
            UC_LOG_I("scan #{} done: {} device(s), {} bus fault(s)",
                     scan.scans(),
                     scan.count(),
                     scan.faults());
            rescan.skipTo(Clock::now());
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
