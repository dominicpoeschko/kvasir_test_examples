// 140_eeprom_eui48: the EUI-48 node address of a Microchip 11AA02E48 (UNI/O, one wire), bit-banged
// on one GPIO with interrupts masked, read again every second whether a part is there or not.
//
// What it shows
//   - kvasir_devices' Kvasir::Eeprom11AA02E48::readMacBlocking<Clock, Pin, Timing>(): the standby
//     pulse, the start header 0x55 the part learns the bit period from, the device address, READ
//     and the word address 0x00FA, six bytes Manchester coded at T_E = 50 us with MAK / NoMAK
//     and the part's SAK after each byte, and one warning after the read when bits came back
//     without their middle edge
//   - a timed bit-banged read with interrupts masked (Kvasir::Nvic::InterruptGuard) on the
//     hardware timer's delay (HW::TimerClock spins on the 64-bit TIMER counter and needs no
//     interrupt; SysTick's delay counts its own overrun interrupt, which is masked here)
//   - the attempts as a loop of the example's own, unmasked between two reads: the driver's
//     readMacBlockingRetry() is the same loop inside one masked section
//   - the EUI-48 from the protected block 0xFA-0xFF and the EUI-64 made from it by putting
//     0xFFFE between OUI and extension (data sheet 7.2, 7.2.1)
//   - recovery by itself: a part fitted (or pulled off) while it runs is found (or reported
//     missing) at the next period, no reset
//
// Wiring: SCIO on the board's `onewire` pin (take a DS18B20 off it) with a 2.2 k pull-up to 3V3,
// VCC to 3V3, VSS to GND. README.md has why 2.2 k and not the 1-Wire 4.7 k.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/11AA02E48.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>

using namespace std::chrono_literals;

namespace HW {
// SCIO starts released; the driver switches it between input and driven low.
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutput(Pin::led{}), makeInput(Pin::onewire{}));
};
}   // namespace HW

// The read's clock: a hardware counter, so a delay with interrupts masked keeps its length.
using Clock = HW::TimerClock;
using Scio  = HW::Pin::onewire;
using Part  = Kvasir::Eeprom11AA02E48::DefaultTiming;

// SysTick stays in the list: it stamps the log lines (HWConfigCommon.hpp's LogClock).
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         HW::SystickClock,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig>;

namespace {
constexpr std::size_t attempts = 3;
constexpr auto        period   = 1s;

// One read: 1000 us low + 650 us standby + 10 us THDR, then 11 bytes (header, address, READ, two
// address bytes, six data) of 10 bit periods each.
constexpr auto readTime
  = 1660us + 11 * 10 * 2 * std::chrono::duration_cast<std::chrono::microseconds>(Part::halfBit);
static_assert(attempts * readTime < period,
              "every attempt of a period fits in the period");

struct Result {
    std::optional<std::array<std::byte, 6>> mac;
    std::size_t                             attempts{};
    std::chrono::microseconds               longest{};   // the longest masked read
};

Result readEui() {
    Result r{};
    while(!r.mac && r.attempts < attempts) {
        ++r.attempts;
        auto const start = Clock::now();
        {
            // The whole read is timed by delays: a stretched half bit is a Manchester violation
            // the part answers by going idle (the driver's comment, data sheet 3.7).
            Kvasir::Core::IrqGuard const guard{};
            r.mac = Kvasir::Eeprom11AA02E48::readMacBlocking<Clock, Scio, Part>();
        }
        auto const took
          = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start);
        if(took > r.longest) { r.longest = took; }
        Clock::delay(
          10us);   // TSS, Table 1-2 param 10; each read starts with a standby pulse anyway
    }
    return r;
}

std::uint8_t at(std::array<std::byte,
                           6> const& m,
                std::size_t          i) {
    return std::to_integer<std::uint8_t>(m[i]);
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I("140_eeprom_eui48: 11AA02E48 on GPIO{}, T_E {}, up to {} reads every {}",
             Kvasir::Io::pinNumber(Scio{}),
             2 * Part::halfBit,
             attempts,
             period);

    HW::Every<Clock> tick{period, Clock::now() + period};
    std::uint32_t    found{};
    std::uint32_t    missing{};

    while(true) {
        if(tick.due()) {
            apply(toggle(HW::Pin::led{}));
            auto const r = readEui();
            if(r.mac) {
                ++found;
                auto const& m = *r.mac;
                UC_LOG_I(
                  "EUI48|{:02x}:{:02x}:{:02x}:{:02x}:{:02x}:{:02x}|eui64={:02x}:{:02x}:{:02x}:ff:"
                  "fe:"
                  "{:02x}:{:02x}:{:02x}|attempts={}|read={}|found={}|missing={}",
                  at(m, 0),
                  at(m, 1),
                  at(m, 2),
                  at(m, 3),
                  at(m, 4),
                  at(m, 5),
                  at(m, 0),
                  at(m, 1),
                  at(m, 2),
                  at(m, 3),
                  at(m, 4),
                  at(m, 5),
                  r.attempts,
                  r.longest,
                  found,
                  missing);
            } else {
                ++missing;
                UC_LOG_I("EUI48|NONE|attempts={}|read={}|found={}|missing={}",
                         r.attempts,
                         r.longest,
                         found,
                         missing);
            }
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
