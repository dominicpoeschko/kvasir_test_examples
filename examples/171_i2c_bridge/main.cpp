// 171_i2c_bridge: I2C parts behind a bridge that is not always on the wire - a buffer or an
// isolator with an enable pin, a port something is plugged into (kvasir_devices
// I2C/Bridge.hpp, BridgeGpio.hpp). Three parts on channel 0 of the i2c bench's TCA9548A
// (0x71): the BH1750 (0x23) behind a bridge whose parts lose their supply when it is off, the
// VEML6030 (0x48) behind one whose parts only lose the wire, the HTU21D-F (0x40) behind a
// port the firmware only senses (the button). Judges itself: BRIDGE|<check>|PASS/FAIL/SKIP,
// then BRIDGE|DONE|ok=..|fail=..; the switch is left with every channel closed.
//
// What it shows
//   - Kvasir::I2C::GpioBridge<HW::Pin::bridge_en> as the base of a bridge description, with
//     `whileOff`, `settle` and `start`, and the description in the Startup list for its pin
//     claim
//   - BehindBridge<Bridge, Device<..., MuxGate<Switch, 0>>>: a bridge and a switch channel
//     between one part and the controller
//   - the Bus owns the lines: bus.bridge<B>().on() / off() / state(), off -> settling -> on ->
//     closing -> off
//   - while a bridge is off its parts are left alone: link() == Link::offline, no
//     transaction, no error, not absent, not valid; a write set meanwhile is sent when it is
//     back
//   - back on: WhileOff::unpowered brings the part up from the start (bringUps() steps),
//     WhileOff::disconnected carries on where it was
//   - SensedBridge<Source>: a port the firmware does not switch, only senses (the button
//     between Pin::button and GND: pressed = plugged); offline while not plugged, up a
//     `settle` after it is
//   - the port's EngineFeatures::switchable, which every bridged device needs
//
// The bench's bridge pins drive no buffer: the parts stay on the wire, and what the run shows
// is the engine leaving them alone (README).
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Devices/Engine/EngineFeatures.hpp>
#include <kvasir/Devices/I2C/Bridge.hpp>
#include <kvasir/Devices/I2C/BridgeGpio.hpp>
#include <kvasir/Devices/I2C/Bus.hpp>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/Mux.hpp>
#include <kvasir/Devices/I2C/chips/Bh1750.hpp>
#include <kvasir/Devices/I2C/chips/Htu21d.hpp>
#include <kvasir/Devices/I2C/chips/Tca9548a.hpp>
#include <kvasir/Devices/I2C/chips/Veml6030.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock, 400'000, 6>;

// A bridged device needs a port that can take its part off the wire.
using SwI2c = Kvasir::Engine::WithFeatures<I2c, Kvasir::Engine::EngineFeatures{.switchable = true}>;

namespace Engine = Kvasir::Engine;
namespace I2C    = Kvasir::I2C;
namespace Chips  = Kvasir::I2C::Chips;

using Switch = I2C::Device<SwI2c, Clock, Chips::Tca9548a, Engine::At<0x71>>;   // the bench's switch
template<typename C, typename Config = Engine::DefaultConfig>
using OnCh0 = I2C::Device<SwI2c, Clock, C, Config, Kvasir::NoReset, I2C::MuxGate<Switch, 0>>;

/// A GpioBridge that also remembers the level it last drove: the run checks the enable with it
/// (an output's pad is not read back here).
template<typename Pin>
struct Watched : I2C::GpioBridge<Pin> {
    static void drive(bool active) {
        I2C::GpioBridge<Pin>::drive(active);
        high_ = active;
    }

    static bool isHigh() { return high_; }

private:
    static inline bool high_{};
};

/// A buffer whose parts lose their supply with it: off at the first turn, 20 ms to settle.
struct Ext : Watched<HW::Pin::bridge_en> {
    static constexpr auto whileOff = Engine::WhileOff::unpowered;
    static constexpr auto settle   = 20ms;
    static constexpr auto start    = I2C::BridgeStart::off;
};

/// An isolator whose parts keep their supply: only the wire goes.
struct Split : Watched<HW::Pin::bridge_en2> {
    static constexpr auto whileOff = Engine::WhileOff::disconnected;
    static constexpr auto settle   = 5ms;
};

/// What the firmware only senses: the button stands in for a plug-detect pin (low = plugged).
struct PlugDetect {
    static bool active() { return !get<0>(apply(read(HW::Pin::button{}))); }
};

struct Plug : I2C::SensedBridge<PlugDetect> {
    static constexpr auto whileOff = Engine::WhileOff::unpowered;
    static constexpr auto settle   = 50ms;   // and the debounce
};

using Light   = I2C::BehindBridge<Ext, OnCh0<Chips::Bh1750, Engine::At<0x23>>>;
using Ambient = I2C::BehindBridge<Split, OnCh0<Chips::Veml6030<>, Engine::At<0x48>>>;
using Humid   = I2C::BehindBridge<Plug, OnCh0<Chips::Htu21d>>;
using Parts   = I2C::Bus<SwI2c, Clock, Switch, Light, Ambient, Humid>;

static_assert(Parts::bridges == 3 && Parts::switches == 1);
static_assert(Light::bridged && !Switch::bridged);

namespace HW {
/// The LED, the button with its pull-up, and the two enables as outputs, low (off): this is
/// what provides the pins the bridges claim.
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutput(Pin::led{}),
             action(Kvasir::Io::Action::inputPU, Pin::button{}),
             clear(Pin::bridge_en{}),
             makeOutput(Pin::bridge_en{}),
             clear(Pin::bridge_en2{}),
             makeOutput(Pin::bridge_en2{}));
};
}   // namespace HW

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         I2c,
                                         Ext,
                                         Split>;

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(std::string_view check,
           bool             good) {
    (good ? ok : fail) += 1;
    UC_LOG_I("BRIDGE|{}|{}", check, good ? std::string_view{"PASS"} : std::string_view{"FAIL"});
}

std::string_view stateName(I2C::BridgeState s) {
    switch(s) {
    case I2C::BridgeState::off:      return "off";
    case I2C::BridgeState::settling: return "settling";
    case I2C::BridgeState::on:       return "on";
    case I2C::BridgeState::closing:  return "closing";
    }
    return "?";
}

/// Turns the bus and the parts until `done()` or `limit`; `each()` runs after every turn.
template<typename Done,
         typename Each>
bool run(Parts&                    bus,
         std::chrono::milliseconds limit,
         Done                      done,
         Each                      each) {
    auto const end = Clock::now() + limit;
    while(Clock::now() < end) {
        I2c::turn();
        bus.turn();
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
        each();
        if(done()) { return true; }
    }
    return false;
}

template<typename Done>
bool run(Parts&                    bus,
         std::chrono::milliseconds limit,
         Done                      done) {
    return run(bus, limit, done, [] {});
}

void runFor(Parts&                    bus,
            std::chrono::milliseconds limit) {
    static_cast<void>(run(bus, limit, [] { return false; }));
}

/// The states a line went through, each change once: off -> settling -> on is 0 1 2.
struct StateTrail {
    I2C::BridgeState last{I2C::BridgeState::off};
    std::uint32_t    trail{};   // four bits a state, the newest lowest
    std::uint32_t    changes{};

    void see(I2C::BridgeState s) {
        if(s == last) { return; }
        last  = s;
        trail = (trail << 4U) | static_cast<std::uint32_t>(s);
        ++changes;
    }
};

void offPhase(Parts& bus) {
    auto const& light   = bus.get<Light>();
    auto const& ambient = bus.get<Ambient>();
    runFor(bus, 2s);
    UC_LOG_I("BRIDGE|info|after 2 s off: light {} samples, ambient {}, enable pins {} {}",
             light.samples(),
             ambient.samples(),
             Ext::isHigh(),
             Split::isHigh());
    judge("start_off", bus.bridge<Ext>().state() == I2C::BridgeState::off && !Ext::isHigh());
    judge("offline", light.link() == Kvasir::Link::offline && ambient.offline());
    judge("left_alone",
          light.samples() == 0 && light.errors() == 0 && !light.absent() && !light.valid());
    judge("bus_valid", bus.valid() && bus.offlineCount() >= 2 && bus.errors() == 0);
}

void onPhase(Parts& bus) {
    auto&      light = bus.get<Light>();
    StateTrail trail{};
    bus.bridge<Ext>().on();
    bus.bridge<Split>().on();
    bool const up = run(
      bus,
      3s,
      [&] { return light.valid() && bus.get<Ambient>().valid(); },
      [&] { trail.see(bus.bridge<Ext>().state()); });
    UC_LOG_I("BRIDGE|info|on: trail {:#x}, light {} bring-ups, ambient {}",
             trail.trail,
             light.bringUps(),
             bus.get<Ambient>().bringUps());
    judge("on_settling_on", trail.trail == 0x12U && Ext::isHigh());
    judge("up", up && light.link() == Kvasir::Link::answering && light.bringUps() == 1);
}

void offAgainPhase(Parts& bus) {
    auto const& light   = bus.get<Light>();
    auto&       ambient = bus.get<Ambient>();
    bus.bridge<Ext>().off();
    bus.bridge<Split>().off();
    auto const asked = bus.bridge<Ext>().state();   // closing: the pin waits for the wire
    bool const off
      = run(bus, 500ms, [&] { return bus.bridge<Ext>().state() == I2C::BridgeState::off; });
    auto const lightSamples = light.samples();
    auto const ambientSeen  = ambient.samples();
    auto const errors       = bus.errors();
    // set while offline (persistence 2 instead of 1; the same value would owe nothing):
    // owed, sent when the part is back
    auto const writes = ambient.writes<Ambient::Chip::Config>();
    ambient.set<Ambient::Chip::Config>(
      static_cast<std::uint16_t>(Ambient::Chip::Config::initial | 0x0010U));
    runFor(bus, 1500ms);
    UC_LOG_I("BRIDGE|info|off: {} first, light samples {} -> {}",
             stateName(asked),
             lightSamples,
             light.samples());
    judge("closing_off", asked == I2C::BridgeState::closing && off && !Ext::isHigh());
    judge("silent_while_off",
          light.samples() == lightSamples && ambient.samples() == ambientSeen
            && bus.errors() == errors && light.offline() && ambient.offline());
    judge("set_owed",
          ambient.writes<Ambient::Chip::Config>() == writes
            && ambient.pending<Ambient::Chip::Config>());
}

void backPhase(Parts& bus) {
    auto&      light   = bus.get<Light>();
    auto&      ambient = bus.get<Ambient>();
    auto const writes  = ambient.writes<Ambient::Chip::Config>();
    bus.bridge<Ext>().on();
    bus.bridge<Split>().on();
    bool const up
      = run(bus, 3s, [&] { return light.valid() && ambient.valid() && !ambient.pending(); });
    UC_LOG_I("BRIDGE|info|back: light {} bring-ups, ambient {}, ambient config writes {} -> {}",
             light.bringUps(),
             ambient.bringUps(),
             writes,
             ambient.writes<Ambient::Chip::Config>());
    judge("unpowered_brought_up", up && light.bringUps() == 2);
    judge("disconnected_carries_on", up && ambient.bringUps() == 1);
    judge("set_sent", ambient.writes<Ambient::Chip::Config>() > writes);
    judge("no_errors", bus.errors() == 0);
}

void plugPhase(Parts& bus) {
    auto& humid = bus.get<Humid>();
    if(PlugDetect::active()) {
        UC_LOG_W("BRIDGE|info|the button is held at the start: not plugged cannot be shown");
    } else {
        judge("unplugged_offline", humid.offline() && humid.samples() == 0 && !humid.absent());
    }
    UC_LOG_I("PLUG|press the button (Pin::button to GND) within 10 s to plug the HTU21D-F in");
    bool const plugged = run(bus, 10s, [] { return PlugDetect::active(); });
    if(!plugged) {
        UC_LOG_I("PLUG|SKIP|nobody pressed it");
        return;
    }
    bool const up = run(bus, 3s, [&] { return humid.valid(); });
    UC_LOG_I("PLUG|{}|up {}, {} bring-ups", up ? "PASS" : "FAIL", up, humid.bringUps());
    (up ? ok : fail) += 1;
}

/// Leaves the switch with every channel closed (the bus is no longer turned).
void closeSwitch() {
    I2C::Device<I2c, Clock, Chips::Tca9548a, Engine::At<0x71>> sw{};
    auto const                                                 end = Clock::now() + 1s;
    sw.set<Chips::Tca9548a::Channels>(0);
    while(Clock::now() < end && (sw.pending() || !sw.valid())) {
        I2c::turn();
        sw.turn();
    }
    UC_LOG_I("BRIDGE|info|switch closed: {}", !sw.pending());
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "171_i2c_bridge: BH1750, VEML6030, HTU21D-F on channel 0 of the TCA9548A at 0x71, "
      "behind a GPIO bridge (GPIO{}, unpowered), a second (GPIO{}, disconnected) and the "
      "button (GPIO{}, sensed)",
      Kvasir::Io::pinNumber(HW::Pin::bridge_en{}),
      Kvasir::Io::pinNumber(HW::Pin::bridge_en2{}),
      Kvasir::Io::pinNumber(HW::Pin::button{}));

    Parts      bus{};
    bool const switchUp = run(bus, 2s, [&] { return bus.get<Switch>().valid(); });
    UC_LOG_I("BRIDGE|parts|switch {}|light {}|ambient {}|humid {}",
             switchUp,
             bus.get<Light>().link(),
             bus.get<Ambient>().link(),
             bus.get<Humid>().link());
    judge("switch_up", switchUp);

    offPhase(bus);
    onPhase(bus);
    offAgainPhase(bus);
    backPhase(bus);
    plugPhase(bus);
    UC_LOG_I("BRIDGE|info|line states: ext {}, split {}, plug {}",
             stateName(bus.bridge<Ext>().state()),
             stateName(bus.bridge<Split>().state()),
             stateName(bus.bridge<Plug>().state()));

    bus.bridge<Ext>().off();
    bus.bridge<Split>().off();
    runFor(bus, 200ms);
    closeSwitch();
    UC_LOG_I("BRIDGE|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        I2c::turn();
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
