// 242_turned_device: a driver that is an object, turned by the Startup list. A device object does all its work in
// turn(); one that nobody turns is silent - nothing goes to its part, nothing is logged, and set() looks as if it
// worked.
//
// What it shows
//   - Kvasir::Startup::Turned<object> (kvasir/Port/Extends.hpp): an object of static storage as an entry of the
//     Startup list. Startup::run<Kvasir::Hook::MainLoop>() then turns it with everything else, in list order
//   - the trap it is for: a second device on the same bus that is not in the list and not turned by hand. Its link()
//     stays `starting`, its turns() stays 0
//   - DrivenByHand<Turned<object>>: declared so, an object that is listed as well does not compile (not shown running)
//
// Turned is a choice, not a must. A device that is a local of main or a member of a class cannot be listed and is
// turned by its owner: `device.turn();` in the loop, as in 48_i2c_mpu6050 and 234_i2s_codec_es8311.
//
// The bus and the lamp on it are simulated, so there is nothing to wire: see 183_fault_backoff.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/BusTypes.hpp>
#include <kvasir/Devices/Engine/Groups.hpp>
#include <kvasir/Devices/I2C/Controller/Request.hpp>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
// A lamp: register 0 says that it is there, register 1 is its brightness.
struct Lamp {
    static constexpr std::string_view      name          = "LAMP";
    static constexpr Kvasir::I2C::Address7 address       = 0x30;
    static constexpr std::size_t           registerBytes = 1;
    static constexpr std::array            init{
      Kvasir::Engine::Step::read({.reg = 0x00, .count = 1, .offset = 0})};

    using Brightness = Kvasir::Engine::Groups::Byte<0x01>;
    using Writes     = Kvasir::Engine::List<Brightness>;
};

// A queued I2C master in shape, with a lamp at 0x30 and one at 0x31. An entry of its own: its turn is in the list too.
struct SimBus {
    using Result  = Kvasir::Bus::Outcome;
    using Request = Kvasir::I2C::Queue::I2CRequest<16>;

    static inline std::array<Request, 4>      queue{};
    static inline std::size_t                 queued{};
    static inline std::array<std::uint8_t, 2> brightness{};

    static bool submit(Request const& r) {
        if(queued == queue.size()) { return false; }
        queue[queued] = r;
        queued        = queued + 1;
        return true;
    }

    static Result answer(Request& r) {
        if((r.address & 0xFEU) != 0x30U || r.prefixBytes != 1) { return Result::nack; }
        if(!r.sendData.empty() && r.prefix[0] == std::byte{1}) {
            brightness[r.address & 1U] = std::to_integer<std::uint8_t>(r.sendData[0]);
        }
        for(auto& b : r.receiveData) { b = std::byte{0}; }
        return Result::ok;
    }

    static void turn() {
        for(std::size_t i = 0; i < queued; ++i) { queue[i].callback(answer(queue[i])); }
        queued = 0;
    }

    using Extends = Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &SimBus::turn>;
};

struct AtOther {
    static constexpr std::uint8_t address = 0x31;
};

constinit Kvasir::I2C::Device<SimBus, Clock, Lamp>          lamp{};
constinit Kvasir::I2C::Device<SimBus, Clock, Lamp, AtOther> forgotten{};
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         SimBus,
                                         Kvasir::Startup::Turned<lamp>>;

int main() {
    HW::logBoardBanner();
    UC_LOG_I("242_turned_device: two lamps, one in the Startup list, one that nobody turns");

    // Any time: a device keeps the value and writes it once its part is up. Both calls look the same.
    lamp.set<Lamp::Brightness>(80);
    forgotten.set<Lamp::Brightness>(80);

    Kvasir::Deadline<Clock> report{1s};   // once
    HW::Every<Clock>        blink{500ms};
    while(true) {
        Startup::run<Kvasir::Hook::MainLoop>();   // the stack check, the bus, the lamp

        if(report.due()) {
            UC_LOG_I("in the list: {}, turned {}, brightness {}",
                     lamp.link(),
                     lamp.turns() != 0,
                     SimBus::brightness[0]);
            UC_LOG_I("forgotten:   {}, turned {}, brightness {}",
                     forgotten.link(),
                     forgotten.turns() != 0,
                     SimBus::brightness[1]);
            bool const listed = lamp.answering() && SimBus::brightness[0] == 80;
            bool const silent = !forgotten.answering() && SimBus::brightness[1] == 0;
            UC_LOG_I("TURNED|DONE|ok={}|fail={}", listed + silent, 2 - listed - silent);
        }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
    }
}

template struct Kvasir::Startup::Start<Startup>;
