// 21_onewire_ds18b20: a DS18B20 / MAX31820 temperature sensor on a 1-Wire bus, bit-banged on
// one GPIO. The Kvasir take on pico-examples' pio_onewire, without the PIO.
//
// What it shows
//   - kvasir_devices' Kvasir::OneWire<Clock, Pin, BufferSize>: the bus as a state machine
//     polled from the loop (reset pulse, presence, bits at 64 us slots), with the short
//     busy waits done through Clock::delay
//   - Kvasir::Max31820<OneWire, Clock>: the sensor's conversion cycle over it (skip ROM,
//     convert, wait 800 ms, read the scratchpad, check the CRC), a device that acquires and
//     releases the bus around each transaction
//   - the pin as a bidirectional line: driven low, released to the external pull-up
//
// Wiring: the sensor's data pin on the board's `onewire` pin with a 4.7 k resistor to 3V3,
// GND to GND, VDD to 3V3 (parasite power is not supported).
#include "Board.hpp"
#include "Periodic.hpp"
#include "Units.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Util/using_literals.hpp>
//
#include <kvasir/Devices/Max31820.hpp>
#include <kvasir/Devices/OneWire.hpp>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

namespace HW {
// The 1-Wire line starts as an input; the bus driver switches it between input and driven
// low at run time.
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutput(Pin::led{}), makeInput(Pin::onewire{}));
};
}   // namespace HW

using Clock = HW::SystickClock;

// 16 bytes of buffer: the scratchpad read is nine.
using Bus    = Kvasir::OneWire<Clock, HW::Pin::onewire, 16>;
using Sensor = Kvasir::Max31820<Bus, Clock>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig>;

namespace {
constexpr auto logPeriod = 1s;
// The sensor's conversion takes most of that; a log period shorter than it would repeat a
// reading, not produce a new one.
static_assert(logPeriod > Sensor::conversionTime,
              "one reading per log turn needs the conversion to finish in between");
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("21_onewire_ds18b20: DS18B20 on GPIO{}, one reading every {}",
             Kvasir::Io::pinNumber(HW::Pin::onewire{}),
             logPeriod);

    Sensor sensor{};

    HW::Every<Clock> log{logPeriod, Clock::now() + logPeriod};
    std::uint32_t    logged = 0;

    while(true) {
        Bus::turn();     // the bit-level state machine
        sensor.turn();   // the conversion cycle

        if(log.due()) {
            apply(toggle(HW::Pin::led{}));
            // temperature() is the last CRC-checked scratchpad reading, empty after a failed
            // transaction or an absent sensor. It keeps its value until the next conversion
            // has been read back (~800 ms), so what is counted here is log lines, not
            // conversions.
            auto const t   = sensor.temperature();
            auto const raw = sensor.raw();
            if(t && raw) {
                ++logged;
                UC_LOG_I("{:.2f} C (raw {}, line #{})",
                         Kvasir::Units::celsius(*t),
                         static_cast<int>(*raw),
                         logged);
            } else {
                UC_LOG_W("no reading: no sensor answered the reset pulse, or the CRC failed");
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
