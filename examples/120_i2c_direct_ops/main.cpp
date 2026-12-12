// 120_i2c_direct_ops: the two ways a kvasir_devices I2C Device driven on its own reaches the engine, on a real
// part - the TCA9548A switch at 0x71 that the Feather's STEMMA bus carries (any TCA9548A works: set Address).
// The same scenario runs once through the chip's table (the default) and once with the port's
// EngineFeatures::directOps on, and both must do the same on the bus. Judges itself: one line per check, then
// DIRECT|DONE|ok=..|fail=..; the switch is left with every channel closed.
//
// What it shows
//   - the default: Device::turn() calls the engine with its chip's `static constexpr` EngineOps table, one
//     engine per port whatever the chips (a firmware with a dozen chip types saved ~30 KB with it)
//   - `Kvasir::Engine::WithFeatures<Port, F>` with `F.directOps = true`: the device calls its chip's hooks
//     directly, as a device set of one - the engine compiled once per chip type, no loads and indirect calls
//   - that both are the same device to the application: bring-up, a write group with an Initial and a
//     read-back (TCA9548A::Channels: VerifyDelay 1 ms, VerifyInterval 500 ms), an on-demand read, restart()
//     replaying what the application set, the periodic read-back finding nothing wrong
//   - what an idle turn() costs either way (the README has what each costs in flash)
//   - 120_i2c_direct_ops_lean (the same source, I2C_DIRECT_OPS_LEAN): the queued master with its optional parts off
//     (`queueFeatures{.latency = false, .counters = false, .timeoutSnapshot = false}`, kvasir_devices BusTypes.hpp):
//     the same scenario, the same results, without the ISR's clock read, the counters and the timeout snapshot - and
//     their accessors do not compile (the README has the bytes it saves)
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Devices/BusTypes.hpp>
#include <kvasir/Devices/Engine/EngineFeatures.hpp>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Tca9548a.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// The board's bus with every optional part of the queued master on (counters are off by default).
struct FullI2cConfig : HW::I2cConfig<> {
    static constexpr Kvasir::Bus::QueueFeatures queueFeatures{.counters = true};
};

using FullI2c = Kvasir::I2C::I2CBehaviorQueued<FullI2cConfig, Clock, 4, 16>;

#if defined(I2C_DIRECT_OPS_LEAN)
// The board's bus with every optional part of the queued master off: what is left moves requests, times a lost one
// out, recovers the lines and watches for a dead bus.
struct LeanI2cConfig : HW::I2cConfig<> {
    static constexpr Kvasir::Bus::QueueFeatures queueFeatures{.latency         = false,
                                                              .counters        = false,
                                                              .timeoutSnapshot = false};
};

using I2c = Kvasir::I2C::I2CBehaviorQueued<LeanI2cConfig, Clock, 4, 16>;

template<typename B>
concept HasOptionalParts = requires {
    B::timeouts();
    B::takeLatency();
    B::lastTimeout();
};
static_assert(HasOptionalParts<FullI2c> && !HasOptionalParts<I2c>,
              "a part that is off has no accessor");
constexpr std::string_view parts = "latency, counters and timeout snapshot off";
#else
using I2c                        = FullI2c;
constexpr std::string_view parts = "every optional part on";
#endif

// The same bus driver with one engine feature changed: its devices call their hooks directly.
using DirectI2c
  = Kvasir::Engine::WithFeatures<I2c, Kvasir::Engine::EngineFeatures{.directOps = true}>;

namespace Chips = Kvasir::I2C::Chips;
using Switch    = Chips::Tca9548a;
using At = Kvasir::Engine::At<0x71>;   // A0 closed on the bench's switch; 0x70 is its default

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

static_assert(!Kvasir::Engine::EngineFeatures{}.directOps,
              "the default: through the table");
static_assert(DirectI2c::features.directOps);

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool good) { (good ? ok : fail) += 1; }

std::string_view verdict(bool good) {
    return good ? std::string_view{"ok"} : std::string_view{"MISMATCH"};
}

// What one scenario saw: the same numbers are expected from both dispatch kinds.
struct Seen {
    bool          up;
    std::uint32_t masksRead;   // how many of the written masks read back as written
    bool          replayed;    // restart() brought the last mask back
    std::uint32_t writes;
    std::uint32_t mismatches;
    std::uint32_t idleCycles;   // one idle turn(), averaged
};

template<typename Dev,
         typename Done>
bool runUntil(Dev&                      d,
              Done                      done,
              std::chrono::milliseconds limit) {
    auto const end = Clock::now() + limit;
    while(Clock::now() < end) {
        I2c::turn();
        d.turn();
        if(done()) { return true; }
    }
    return false;
}

template<typename Dev>
std::uint8_t readSelected(Dev& d) {
    static_cast<void>(d.template request<Switch::Selected>());
    std::uint8_t got = 0xFF;
    static_cast<void>(runUntil(
      d,
      [&] {
          if(!d.fresh()) { return false; }
          got = d.latest();
          return true;
      },
      100ms));
    return got;
}

template<typename Port>
Seen scenario(std::string_view name) {
    using Dev = Kvasir::I2C::Device<Port, Clock, Switch, At>;
    Dev  sw{};
    Seen s{};
    s.up = runUntil(sw, [&] { return sw.valid(); }, 1s);

    std::uint32_t written = 0;
    for(std::uint8_t const mask : {std::uint8_t{0x01}, std::uint8_t{0x80}, std::uint8_t{0x5A}}) {
        sw.template set<Switch::Channels>(mask);
        ++written;
        static_cast<void>(runUntil(
          sw,
          [&] { return !sw.pending() && sw.template writes<Switch::Channels>() >= written; },
          100ms));
        if(readSelected(sw) == mask) { ++s.masksRead; }
    }

    // restart(): as after power-on - bring-up, Initial (0) unless the application set a value: 0x5A again
    sw.restart();
    s.replayed
      = runUntil(sw, [&] { return sw.valid() && !sw.pending(); }, 1s) && readSelected(sw) == 0x5A;

    // a periodic read-back (every 500 ms) on the way: it finds what was written
    static_cast<void>(runUntil(sw, [] { return false; }, 1200ms));

    // what an idle turn costs: nothing due for the next ~500 ms
    constexpr std::uint32_t turns = 2000;
    auto const              t0    = Clock::now();
    for(std::uint32_t i = 0; i < turns; ++i) { sw.turn(); }
    auto const ticks = static_cast<std::uint64_t>((Clock::now() - t0).count());
    s.idleCycles
      = static_cast<std::uint32_t>(ticks * (HW::clockSpeedValue / Clock::period::den) / turns);

    // leave every channel closed
    sw.template set<Switch::Channels>(0);
    static_cast<void>(runUntil(sw, [&] { return !sw.pending(); }, 100ms));

    s.writes        = sw.template writes<Switch::Channels>();
    s.mismatches    = sw.template mismatches<Switch::Channels>();
    bool const good = s.up && s.masksRead == 3 && s.replayed && s.mismatches == 0;
    judge(good);
    UC_LOG_I(
      "DIRECT|{}|up:{}|masks read back {}/3|restart replayed 0x5A:{}|{} writes|{} mismatches|idle "
      "turn "
      "{} cycles|{}",
      name,
      s.up,
      s.masksRead,
      s.replayed,
      s.writes,
      s.mismatches,
      s.idleCycles,
      verdict(good));
    return s;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "120_i2c_direct_ops: {} at {:#04x} on I2C{} ({}), through its table, then with directOps",
      Switch::name,
      At::address,
      HW::Board::i2cInstance,
      parts);

    auto const table  = scenario<I2c>("TABLE");
    auto const direct = scenario<DirectI2c>("DIRECT");

    bool const same = table.up == direct.up && table.masksRead == direct.masksRead
                   && table.replayed == direct.replayed && table.writes == direct.writes
                   && table.mismatches == direct.mismatches;
    judge(same);
    UC_LOG_I("DIRECT|SAME|both kinds did the same|{}", verdict(same));
    UC_LOG_I("DIRECT|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        I2c::turn();
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
