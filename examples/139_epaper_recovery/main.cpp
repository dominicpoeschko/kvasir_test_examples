// 139_epaper_recovery: the SSD1680 e-paper driver brings itself up again after a failure. No panel
// is fitted: the driver runs on the board's SPI bus and three free pins as it would with one, and
// BUSY is a line of the example's own that reads high while the word `ScriptedBusy::holdBusy` is
// set. It starts set, so the bring-up fails twice on a BUSY that never drops; then the example
// clears it and the panel comes up by itself. Once up it draws a counter every 2 s. Set the word
// again (kvasir_bench.py poke) and the next refresh fails, clear it and the panel is back.
//
// What it shows
//   - Kvasir::Display::Ssd1680 (kvasir_devices/.../Display/Ssd1680.hpp) on Display::SpiDcsBus over
//     the RP queued SPI master (chip/rp_common/SPIQueued.hpp): the one display transport, its
//     commands queued, never waited for, D/C flipped inside one chip select per command
//   - a panel config in the lowerCamel spelling, derived from Ssd1680Defaults (busyTimeout,
//     retryAfter as std::chrono::milliseconds; a retryAfter of 0 is a compile error)
//   - a failure (BUSY stuck high past busyTimeout, or a failed transfer) logged once by the
//     driver and counted in failures()
//   - the reset pulse and the whole bring-up retryAfter later, by the driver itself (no
//     restart() in this file); the pause doubles while the panel keeps failing (Kvasir::Retry) and
//     starts over once a bring-up completed
//   - a driver's failure path run on a bare board: a BusyLine policy of the example's own
//   - self-judging: CHECK lines with the measured spacing, then a DONE line
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Devices/Display/SpiDcsBus.hpp>
#include <kvasir/Devices/Display/Ssd1680.hpp>
#include <kvasir/Devices/GpioReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

// No module: CS, D/C and RES# on pins the board header names but nothing here drives otherwise.
namespace Epaper {
using Cs  = HW::Pin::spi_cs;
using Dc  = HW::Pin::spi_cs2;
using Rst = HW::Pin::pwm_out;
}   // namespace Epaper

namespace HW {
// CS idle high, D/C an output, RES# low (held in reset until the driver lets go).
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeOutput(Pin::led{}),
                                                   makeOutputInitHigh(Epaper::Cs{}),
                                                   makeOutput(Epaper::Dc{}),
                                                   makeOutput(Epaper::Rst{}));
};
}   // namespace HW

using Clock = HW::SystickClock;

// Write-only, as the SSD1680 modules are wired (no MISO); 4 MHz, well under its 20 MHz.
using Bus
  = HW::SpiStack<4'000'000, Kvasir::Hal::ClockMode::mode0, Kvasir::Io::NotUsed<>, std::ratio<1, 4>>;
using Spi = Bus::Queued;

struct EpdBusConfig : Kvasir::Display::SpiDcsBusDefaults {
    static constexpr Kvasir::Units::Hertz writeClock = Kvasir::Units::hertz(4'000'000);
};

using EpdBus = Kvasir::Display::SpiDcsBus<Spi, Clock, Epaper::Cs, Epaper::Dc, EpdBusConfig>;

/// BUSY as the controller would drive it, scripted: high while the word is not 0. Zero-initialised
/// on purpose (main sets it): in .bss it is a data symbol `kvasir_bench.py poke` finds by name,
/// in .data (executable in these images) it shows as code and is not found.
struct ScriptedBusy {
    static inline std::uint32_t volatile holdBusy{};

    static bool busy() { return holdBusy != 0; }
};

// Short times so the run takes seconds; the defaults are busyTimeout 10 s (a full refresh
// takes about 3 s) and retryAfter 10 s (a bring-up is a full refresh, ~3 s of flashing).
struct EpdConfig : Kvasir::Display::Ssd1680Defaults {
    static constexpr std::chrono::milliseconds busyTimeout{2'000};
    static constexpr std::chrono::milliseconds retryAfter{3'000};
};

using Epd = Kvasir::Display::
  Ssd1680<Clock, EpdBus, Kvasir::GpioReset<Epaper::Rst>, ScriptedBusy, EpdConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         Bus::Dma,
                                         Spi>;

namespace {
using Ms = std::chrono::milliseconds;

constexpr std::uint32_t allPages = (std::uint32_t{1} << static_cast<unsigned>(Epd::pages)) - 1U;

/// The counter as a bar pattern across the first page: something that differs every time.
void drawCounter(std::uint32_t n) {
    for(auto& page : Epd::pageRam()) { page.fill(0); }
    auto& top = Epd::pageRam()[0];
    for(std::size_t x = 0; x < top.size(); ++x) {
        top[x] = static_cast<std::uint8_t>(((x / 8U + n) % 2U) == 0U ? 0xFFU : 0x00U);
    }
    Epd::pagesChanged(allPages);
}

std::uint32_t okCount{};
std::uint32_t failCount{};

/// One CHECK line: what was measured, the window it must fall in.
void check(std::string_view what,
           long long        got,
           long long        low,
           long long        high) {
    bool const ok = got >= low && got <= high;
    UC_LOG_I("EPAPER|CHECK|{}|{} ms in [{}, {}]|{}",
             what,
             got,
             low,
             high,
             ok ? std::string_view{"ok"} : std::string_view{"FAIL"});
    if(ok) {
        ++okCount;
    } else {
        ++failCount;
    }
}

/// The driver's pause after the k-th failure in a row: retryAfter, doubling, at most 10 min.
constexpr long long pauseAfter(std::uint32_t k) {
    long long p = EpdConfig::retryAfter.count();
    for(std::uint32_t i = 1; i < k && p < 600'000; ++i) { p *= 2; }
    return p < 600'000 ? p : 600'000;
}

// The reset pulse and the wait after it (Ssd1680::ResetPulse + ResetToCommand).
constexpr long long resetMs = (Epd::resetPulse + Epd::resetToCommand).count();

long long msBetween(Clock::time_point a,
                    Clock::time_point b) {
    return std::chrono::duration_cast<Ms>(b - a).count();
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "139_epaper_recovery: {} {}x{} on SPI{}, no panel fitted, BUSY scripted; busyTimeout "
      "{} ms, retryAfter {} ms",
      Epd::name,
      Epd::width,
      Epd::height,
      Bus::SpiConfig::instance,
      EpdConfig::busyTimeout.count(),
      EpdConfig::retryAfter.count());

    ScriptedBusy::holdBusy = 1;   // the first two bring-ups fail on it
    Epd::restart();

    bool              scripted = true;   // the boot part: BUSY held until the second failure
    bool              up       = false;
    std::uint32_t     seen     = 0;   // Epd::failures() as last looked at
    std::uint32_t     streak   = 0;   // failures since the panel was last up
    std::uint32_t     counter  = 0;
    Clock::time_point lastFailure{};
    HW::Every<Clock>  tick{2s, Clock::now() + 2s};

    while(true) {
        Epd::turn();
        auto const now = Clock::now();

        if(Epd::failures() != seen) {
            seen = Epd::failures();
            ++streak;
            UC_LOG_I("EPAPER|FAIL|failures={}|streak={}|refreshes={}",
                     seen,
                     streak,
                     Epd::refreshes());
            if(streak >= 2) {
                // The pause, the reset, then busyTimeout on a BUSY that never dropped. 2 ms
                // early is allowed: both ends are read after the driver's turn(), in whole ms.
                auto const want = pauseAfter(streak - 1) + resetMs + EpdConfig::busyTimeout.count();
                check("failure after the one before",
                      msBetween(lastFailure, now),
                      want - 2,
                      want + 100);
            }
            lastFailure = now;
            up          = false;
            if(scripted && streak == 2) { ScriptedBusy::holdBusy = 0; }   // the "panel" works again
        }

        if(Epd::ready() && !up) {
            up = true;
            UC_LOG_I("EPAPER|UP|failures={}|refreshes={}", Epd::failures(), Epd::refreshes());
            if(streak != 0) {
                auto const want = pauseAfter(streak);
                check("up after the last failure", msBetween(lastFailure, now), want, want + 500);
                UC_LOG_I("EPAPER|DONE|ok={}|fail={}", okCount, failCount);
            }
            scripted = false;
            streak   = 0;   // the driver's pause starts over too
        }

        if(tick.due() && Epd::ready()) {
            drawCounter(++counter);
            UC_LOG_I("EPAPER|TICK|counter={}|refreshes={}|failures={}",
                     counter,
                     Epd::refreshes(),
                     Epd::failures());
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
