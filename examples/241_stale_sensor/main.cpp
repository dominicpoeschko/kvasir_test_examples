// 241_stale_sensor: a motion sensor whose supply dips for a moment. It is on the bus afterwards, acknowledges every
// transaction, and is asleep: it never has a new sample. Without a limit the driver would show the last one as valid
// for ever. `staleAfter` in the description of its read group is that limit (kvasir_devices Engine/Device.hpp).
//
// What it shows
//   - Chips::Mpu6050 states `staleAfter = 5 s`: that long without a new sample and valid() is false, link() is
//     `starting`, one line says so and the part is brought up again - which wakes it. Nothing in this file helps
//   - a part that the bring-up does not cure is brought up again after 1, 2, 4, 8, 8, ... limits, and the line is not
//     repeated until it has had a sample
//   - bringUps() counts each of them
//   - another limit for a product: a description of one's own derived from the chip's (struct Impatient below)
//
// The bus and the two sensors on it are simulated, so there is nothing to wire: see 183_fault_backoff.
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/BusTypes.hpp>
#include <kvasir/Devices/I2C/Controller/Request.hpp>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Mpu6050.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
// -- 1. the sensors on the simulated bus: an MPU-6050 as far as its driver can tell -----------------------------------

struct Part {
    static constexpr std::uint8_t intStatus
      = 0x3A;   // bit 0: a new sample; then the fourteen data bytes
    static constexpr std::uint8_t power
      = 0x6B;   // PWR_MGMT_1: bit 7 resets the part, bit 6 is SLEEP
    static constexpr std::uint8_t whoAmI = 0x75;

    std::uint8_t address;
    bool         asleep{true};      // as after its power-up
    bool         startable{true};   // false: it stays asleep whatever it is told

    void write(std::uint8_t reg,
               std::uint8_t value) {
        if(reg != power) { return; }
        asleep = (value & 0xC0U) != 0 || !startable;
    }

    [[nodiscard]] std::byte read(std::uint8_t reg) const {
        switch(reg) {
        case whoAmI:        return std::byte{0x68};
        case intStatus:     return asleep ? std::byte{0} : std::byte{1};
        case intStatus + 5: return std::byte{0x40};   // the high byte of z: 1 g
        default:            return std::byte{0};
        }
    }
};

std::array<Part, 2> parts{
  {{.address = 0x68}, {.address = 0x69}}
};

struct SimBus {
    using Result  = Kvasir::Bus::Outcome;
    using Request = Kvasir::I2C::Queue::I2CRequest<16>;

    static inline std::array<Request, 4> queue{};
    static inline std::size_t            queued{};

    static bool submit(Request const& r) {
        if(queued == queue.size()) { return false; }
        queue[queued] = r;
        queued        = queued + 1;
        return true;
    }

    static Result answer(Request& r) {
        auto const p = std::ranges::find(parts, r.address, &Part::address);
        if(p == parts.end() || r.prefixBytes != 1) { return Result::nack; }
        auto reg = std::to_integer<std::uint8_t>(r.prefix[0]);
        for(auto const b : r.sendData) {
            p->write(reg, std::to_integer<std::uint8_t>(b));
            reg = static_cast<std::uint8_t>(reg + 1);
        }
        for(auto& b : r.receiveData) {
            b   = p->read(reg);
            reg = static_cast<std::uint8_t>(reg + 1);
        }
        return Result::ok;
    }

    static void turn() {
        for(std::size_t i = 0; i < queued; ++i) { queue[i].callback(answer(queue[i])); }
        queued = 0;
    }
};

// -- 2. their drivers -------------------------------------------------------------------------------------------------

using Mpu = Kvasir::I2C::Chips::Mpu6050;

// The chip's description with a shorter limit.
struct Impatient : Mpu {
    struct Motion : Mpu::Motion {
        static constexpr auto staleAfter = 1s;
    };

    using Reads = Kvasir::Engine::List<Motion>;
};

struct AtOther {
    static constexpr std::uint8_t address = 0x69;
};

using Usual = Kvasir::I2C::Device<SimBus, Clock, Mpu>;
using Quick = Kvasir::I2C::Device<SimBus, Clock, Impatient, AtOther>;

// -- 3. what is measured ----------------------------------------------------------------------------------------------

using Ms = std::chrono::milliseconds;

// From the dip: when a device stopped being valid, when it was again, and the bring-ups in between.
struct Watch {
    std::optional<Ms> lost{};
    std::optional<Ms> back{};
    std::uint16_t     bringUpsBefore{};

    template<typename D>
    void look(D const& device,
              Ms       sinceDip) {
        if(!lost && !device.valid()) { lost = sinceDip; }
        if(lost && !back && device.valid()) { back = sinceDip; }
    }
};

constexpr bool within(Ms value,
                      Ms from,
                      Ms to) {
    return value >= from && value < to;
}

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

template<typename D>
void judge(std::string_view what,
           D const&         device,
           Watch const&     watch,
           Ms               limit,
           Ms               backBy,
           std::uint16_t    bringUps) {
    auto const lost  = watch.lost.value_or(Ms{0});
    auto const back  = watch.back.value_or(Ms{0});
    auto const count = static_cast<std::uint16_t>(device.bringUps() - watch.bringUpsBefore);
    // the limit counts from the first read that finds nothing new, one period (20 ms) after the last good one
    bool const good = within(lost, limit, limit + 100ms) && within(back, lost, backBy)
                   && count == bringUps && device.answering();
    (good ? ok : fail) += 1;
    UC_LOG_I("STALE|{}|not valid after {}, valid again after {}, {} bring-up(s)|{}",
             what,
             lost,
             back,
             count,
             std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

int main() {
    HW::logBoardBanner();
    UC_LOG_I("241_stale_sensor: two MPU-6050 models; a dip of their supply puts them to sleep");

    Usual usual{};
    Quick quick{};
    Watch usualWatch{};
    Watch quickWatch{};

    std::optional<Clock::time_point> dip{};
    bool                             judged = false;
    HW::Every<Clock>                 blink{500ms};
    while(true) {
        Startup::run<Kvasir::Hook::MainLoop>();
        usual.turn();
        quick.turn();
        SimBus::turn();

        auto const now = Clock::now();
        if(!dip && usual.samples() > 50 && quick.samples() > 50) {   // a second of ordinary work
            dip = now;
            for(auto& part : parts) { part.asleep = true; }
            parts[1].startable        = false;   // this one takes longer to come round
            usualWatch.bringUpsBefore = usual.bringUps();
            quickWatch.bringUpsBefore = quick.bringUps();
            UC_LOG_I("the supply dips: both are asleep, and acknowledge whatever they are asked");
        }
        if(dip && !judged) {
            auto const since = std::chrono::duration_cast<Ms>(now - *dip);
            usualWatch.look(usual, since);
            quickWatch.look(quick, since);
            if(since >= 10s) { parts[1].startable = true; }
            if((usualWatch.back && quickWatch.back) || since >= 30s) {
                judged = true;
                // the first bring-up wakes it
                judge("5 s, woken by the first bring-up", usual, usualWatch, 5s, 6s, 1);
                // brought up after 1 s, 2 s, 4 s and 8 s more: the last one is past the ten seconds
                judge("1 s, not to be woken for 10 s", quick, quickWatch, 1s, 17s, 4);
                UC_LOG_I("STALE|DONE|ok={}|fail={}", ok, fail);
            }
        }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
    }
}

template struct Kvasir::Startup::Start<Startup>;
