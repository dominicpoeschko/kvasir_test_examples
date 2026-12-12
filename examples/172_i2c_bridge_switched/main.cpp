// 172_i2c_bridge_switched: bridges the engine switches itself (kvasir_devices I2C/Bridge.hpp).
// Two GPIO bridges of one ExclusiveGroup in BridgeMode::switched in front of the RV-8803 (0x32)
// and the HTU21D-F (0x40), a BridgeFrontGate on the BH1750 (0x23), and a bridge whose enable is
// an output of the MCP23017 (0x20, GPA0) in front of the VEML6030 (0x48) - all on channel 0 of
// the i2c bench's TCA9548A (0x71), which the example holds open while it runs, so that the
// parts are on the controller's wire as they would be without a switch. Judges itself:
// BRIDGE|<check>|PASS/FAIL, then BRIDGE|DONE|ok=..|fail=..; the switch is left with every
// channel closed and the expander's pins inputs again.
//
// What it shows
//   - `mode = BridgeMode::switched`: nobody calls on(), the engine switches each bridge on for
//     the transactions of its part, and an ExclusiveGroup keeps the two apart, break before
//     make - the two enables' levels are checked every turn and are never high together
//   - a switched bridge's off() / on(): disabled, its part is offline and the other one goes
//     on; enabled again, the part carries on (WhileOff::disconnected, which switched needs)
//   - BridgeFrontGate<PortA, PortB>: a part in front of the bridges that talks only while both
//     are off
//   - PartBridge<Expander, Mcp23017::Output, 0x0001>: the enable is a write of another part of
//     the same Bus, the part behind waits for it, and when the expander starts over, the part
//     behind the bridge is brought up again too
//   - switchOns() per line: the switching without a buffer to look at
//
// BridgeAddresses::separate (one address behind two bridges on the application's word) is not
// shown: the bench has no two parts at one address behind two bridges (README).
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
#include <kvasir/Devices/I2C/chips/Bh1750.hpp>
#include <kvasir/Devices/I2C/chips/Htu21d.hpp>
#include <kvasir/Devices/I2C/chips/Mcp23017.hpp>
#include <kvasir/Devices/I2C/chips/Rv8803.hpp>
#include <kvasir/Devices/I2C/chips/Tca9548a.hpp>
#include <kvasir/Devices/I2C/chips/Veml6030.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using I2c   = HW::I2cBus<Clock, 400'000, 6>;

using SwI2c = Kvasir::Engine::WithFeatures<I2c, Kvasir::Engine::EngineFeatures{.switchable = true}>;

namespace Engine = Kvasir::Engine;
namespace I2C    = Kvasir::I2C;
namespace Chips  = Kvasir::I2C::Chips;

/// The bench's switch, driven by hand before and after the Bus: channel 0 open meanwhile.
using Switch = I2C::Device<I2c, Clock, Chips::Tca9548a, Engine::At<0x71>>;

/// A GpioBridge that also remembers the level it last drove: the "never both" check reads it
/// every turn (an output's pad is not read back here).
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

struct Ports {};   // the ExclusiveGroup: at most one of its bridges is ever active

struct PortA : Watched<HW::Pin::bridge_en> {
    using ExclusiveGroup           = Ports;
    static constexpr auto mode     = I2C::BridgeMode::switched;
    static constexpr auto whileOff = Engine::WhileOff::disconnected;
    static constexpr auto settle   = 2ms;
};

struct PortB : Watched<HW::Pin::bridge_en2> {
    using ExclusiveGroup           = Ports;
    static constexpr auto mode     = I2C::BridgeMode::switched;
    static constexpr auto whileOff = Engine::WhileOff::disconnected;
    static constexpr auto settle   = 2ms;
};

template<typename C, typename Config = Engine::DefaultConfig, typename Gate = Engine::NoGate>
using Dev = I2C::Device<SwI2c, Clock, C, Config, Kvasir::NoReset, Gate>;

using Expander = Dev<Chips::Mcp23017, Engine::At<0x20>>;

/// The enable is GPA0 of the expander, active high: OLAT's Initial 0 is "off".
struct ViaPort : I2C::PartBridge<Expander, Chips::Mcp23017::Output, 0x0001> {
    static constexpr auto whileOff = Engine::WhileOff::unpowered;
    static constexpr auto settle   = 10ms;
};

using Rtc     = I2C::BehindBridge<PortA, Dev<Chips::Rv8803<>>>;
using Humid   = I2C::BehindBridge<PortB, Dev<Chips::Htu21d>>;
using Before  = Dev<Chips::Bh1750, Engine::At<0x23>, I2C::BridgeFrontGate<PortA, PortB>>;
using Ambient = I2C::BehindBridge<ViaPort, Dev<Chips::Veml6030<>, Engine::At<0x48>>>;
using Parts   = I2C::Bus<SwI2c, Clock, Before, Rtc, Humid, Expander, Ambient>;

static_assert(Parts::bridges == 3 && Parts::switches == 0);
static_assert(I2C::BridgeLine<Clock,
                              PortA>::switched
              && !I2C::BridgeLine<Clock,
                                  ViaPort>::switched);

namespace HW {
/// The LED and the two enables as outputs, low (off): this is what provides the pins the
/// bridges claim.
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeOutput(Pin::led{}),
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
                                         PortA,
                                         PortB>;

namespace {
std::uint32_t ok     = 0;
std::uint32_t fail   = 0;
std::uint32_t bothOn = 0;   // turns with both enable pins high, over the whole run

void judge(std::string_view check,
           bool             good) {
    (good ? ok : fail) += 1;
    UC_LOG_I("BRIDGE|{}|{}", check, good ? std::string_view{"PASS"} : std::string_view{"FAIL"});
}

template<typename Done>
bool run(Parts&                    bus,
         std::chrono::milliseconds limit,
         Done                      done) {
    auto const end = Clock::now() + limit;
    while(Clock::now() < end) {
        I2c::turn();
        bus.turn();
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
        if(PortA::isHigh() && PortB::isHigh()) { ++bothOn; }
        if(done()) { return true; }
    }
    return false;
}

void runFor(Parts&                    bus,
            std::chrono::milliseconds limit) {
    static_cast<void>(run(bus, limit, [] { return false; }));
}

/// Writes the switch's channel mask and waits for it: 0x01 opens channel 0, 0 closes all.
bool setChannels(Switch&      sw,
                 std::uint8_t mask) {
    auto const end = Clock::now() + 1s;
    sw.set<Chips::Tca9548a::Channels>(mask);
    while(Clock::now() < end) {
        I2c::turn();
        sw.turn();
        if(sw.valid() && !sw.pending()) { return true; }
    }
    return false;
}

void switchedPhase(Parts& bus) {
    auto&      before = bus.get<Before>();
    auto&      rtc    = bus.get<Rtc>();
    auto&      humid  = bus.get<Humid>();
    bool const all = run(bus, 5s, [&] { return before.valid() && rtc.valid() && humid.valid(); });
    auto const frontSeen = before.samples();
    runFor(bus, 5s);
    UC_LOG_I("BRIDGE|info|samples front {} behind A {} behind B {}; switch-ons A {} B {}",
             before.samples(),
             rtc.samples(),
             humid.samples(),
             bus.bridge<PortA>().switchOns(),
             bus.bridge<PortB>().switchOns());
    judge("all_deliver", all);
    judge("took_turns", bus.bridge<PortA>().switchOns() > 2 && bus.bridge<PortB>().switchOns() > 2);
    judge("one_bringup_each", rtc.bringUps() == 1 && humid.bringUps() == 1);
    judge("front_goes_on", before.samples() > frontSeen && before.errors() == 0);
    judge("switched_is_no_offline", !rtc.offline() && !humid.offline());
    judge("never_both_on", bothOn == 0);
}

void disablePhase(Parts& bus) {
    auto&       rtc   = bus.get<Rtc>();
    auto const& humid = bus.get<Humid>();
    bus.bridge<PortA>().off();
    bool const gone      = run(bus, 1s, [&] { return rtc.offline() && !PortA::isHigh(); });
    auto const rtcSeen   = rtc.samples();
    auto const humidSeen = humid.samples();
    runFor(bus, 2500ms);
    judge("disabled_offline", gone && rtc.samples() == rtcSeen);
    judge("other_goes_on", humid.samples() > humidSeen);
    bus.bridge<PortA>().on();
    bool const back = run(bus, 3s, [&] { return rtc.valid() && rtc.samples() > rtcSeen; });
    judge("enabled_carries_on", back && rtc.bringUps() == 1);
}

void partPhase(Parts& bus) {
    auto&      expander = bus.get<Expander>();
    auto&      ambient  = bus.get<Ambient>();
    bool const offline  = ambient.offline() && ambient.samples() == 0;
    bus.bridge<ViaPort>().on();
    bool const up = run(bus, 3s, [&] { return ambient.valid(); });
    runFor(bus, 200ms);   // a fresh read of the pins
    judge("part_bridge_on", offline && up && expander.latest().pin(0));

    auto const bringUps = ambient.bringUps();
    expander.restart();
    bool const again
      = run(bus, 3s, [&] { return ambient.bringUps() > bringUps && ambient.valid(); });
    UC_LOG_I("BRIDGE|info|expander restart: ambient bring-ups {} -> {}",
             bringUps,
             ambient.bringUps());
    judge("part_restart_follows", again);

    bus.bridge<ViaPort>().off();
    runFor(bus, 300ms);
    judge("part_bridge_off", ambient.offline() && !expander.latest().pin(0));
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "172_i2c_bridge_switched: RV-8803 and HTU21D-F behind switched bridges (GPIO{}, "
      "GPIO{}), BH1750 in front, VEML6030 behind MCP23017 GPA0; TCA9548A 0x71 channel 0",
      Kvasir::Io::pinNumber(HW::Pin::bridge_en{}),
      Kvasir::Io::pinNumber(HW::Pin::bridge_en2{}));

    Switch     sw{};
    bool const open = setChannels(sw, 0x01);
    judge("channel0_open", open);

    Parts bus{};
    bus.get<Expander>().set<Chips::Mcp23017::Direction>(0xFFFE);   // GPA0 an output
    switchedPhase(bus);
    disablePhase(bus);
    partPhase(bus);
    judge("never_both_on_whole_run", bothOn == 0);

    // the expander's pins inputs again, as the bench has them
    bus.get<Expander>().set<Chips::Mcp23017::Direction>(0xFFFF);
    static_cast<void>(run(bus, 500ms, [&] { return !bus.get<Expander>().pending(); }));
    judge("switch_closed", setChannels(sw, 0));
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
