// 183_fault_backoff: the device engine's fault-backoff knobs (kvasir_devices Engine/DeviceConfig.hpp EngineDefaults:
// faultBackoff, faultBackoffLongest, faultBackoffResetOn) measured on the board's clock. Four I2C devices of one chip
// description on a bus the example simulates: its parts ACK the first two steps of their bring-up and NAK the third,
// six times in a row, then answer. Each device's Config sets one knob; the bus measures every pause between a NAKed
// third step and the next bring-up's first read. One `BACKOFF|CHECK` line per device, then `BACKOFF|DONE|ok=..|fail=..`
// once all four are up; then they run on (a read every 100 ms).
//
// What it shows
//   - faultBackoff (default 5 ms): the first pause after a failed bring-up
//   - the doubling: while the faults go on, each pause is twice the last - a part that ACKs the first steps of its
//     bring-up and NAKs a later one keeps doubling (faultBackoffResetOn = scriptCompleted, the default: only a script
//     that goes through starts it over)
//   - faultBackoffLongest (default 1 s): the ceiling the doubling stops at - 15 ms here: 5, 10, 15, 15, 15, 15
//   - faultBackoffResetOn = BackoffReset::anyAck: every ACK starts the pause over, so such a part is retried every
//     faultBackoff - 5 ms each time
//   - a Config redeclares only the knob it changes (`struct Config { static constexpr auto faultBackoffLongest = ...;
//     }`); the rest keep EngineDefaults
//   - recovery by itself: every device answers after its part stops NAKing, without a reset or a hand-made retry
//
// The bus: a queued I2C master's shape (Kvasir::I2C::Queue::I2CRequest, submit(), the Bus::Outcome result), answered
// from the main loop by four part models instead of a peripheral - the engine cannot tell. No wiring.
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
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
// what the simulated parts do: ACK the bring-up's first two steps, NAK the third this often, then answer
constexpr std::uint8_t nakedBringUps = 6;

// A chip description with three Init steps, so a NAK on a later one can be told from one on the first.
struct ThreeStep {
    static constexpr std::string_view      name          = "THREE";
    static constexpr Kvasir::I2C::Address7 address       = 0x2D;
    static constexpr std::size_t           registerBytes = 1;
    static constexpr std::array            init{
      Kvasir::Engine::Step::read({.reg = 0x00, .count = 1, .offset = 0}),
      Kvasir::Engine::Step::write({.reg = 0x01, .payload = {0x11}}),
      Kvasir::Engine::Step::write({.reg = 0x02, .payload = {0x22}})};

    struct Value {
        static constexpr auto       period = 100ms;
        static constexpr std::array steps{
          Kvasir::Engine::Step::read({.reg = 0x03, .count = 1, .offset = 0})};
        using Sample = std::uint8_t;

        [[nodiscard]] static constexpr Sample decode(Kvasir::Bytes data) { return data.u8(0); }
    };

    using Reads = Kvasir::Engine::List<Value>;
};

// the parts, one per device, by address
struct Part {
    std::uint8_t address;
    std::uint8_t naksLeft;
    // an aggregate: `parts` would miss a field initializer
    std::optional<Clock::time_point>
      nakAt{};   // the last NAKed third step, until the next bring-up reads
    std::array<std::uint32_t, nakedBringUps> pausesUs{};
    std::uint8_t                             pauses{};
    std::uint8_t                             value{};
};

std::array<Part, 4> parts{
  {{0x20, nakedBringUps}, {0x21, nakedBringUps}, {0x22, nakedBringUps}, {0x23, nakedBringUps}}
};

// A queued I2C master in shape, answered by the part models from the main loop (where a real one's interrupt would).
struct SimBus {
    using Result  = Kvasir::Bus::Outcome;
    using Request = Kvasir::I2C::Queue::I2CRequest<16>;

    static inline std::array<Request, 8> queue{};
    static inline std::size_t            queued{};

    static bool submit(Request const& r) {
        if(queued == queue.size()) { return false; }   // full: the engine tries again next turn
        queue[queued] = r;
        queued        = queued + 1;
        return true;
    }

    static Result answer(Request& r) {
        auto const p = std::ranges::find(parts, r.address, &Part::address);
        if(p == parts.end() || r.prefixBytes != 1) { return Result::nack; }
        auto const reg = std::to_integer<std::uint8_t>(r.prefix[0]);
        if(!r.receiveData.empty()) {
            if(reg == 0x00 && p->nakAt) {   // a bring-up's first read after a NAKed one: the pause
                auto const us
                  = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - *p->nakAt);
                if(p->pauses < p->pausesUs.size()) {
                    p->pausesUs[p->pauses] = static_cast<std::uint32_t>(us.count());
                    p->pauses              = static_cast<std::uint8_t>(p->pauses + 1);
                }
                p->nakAt.reset();
            }
            p->value = static_cast<std::uint8_t>(p->value + 1);
            std::ranges::fill(r.receiveData, std::byte{p->value});
            return Result::ok;
        }
        if(reg == 0x02 && p->naksLeft > 0) {   // the bring-up's third step
            p->naksLeft = static_cast<std::uint8_t>(p->naksLeft - 1);
            p->nakAt    = Clock::now();
            return Result::nack;
        }
        return Result::ok;
    }

    // every queued request answered, oldest first, its callback run
    static void turn() {
        for(std::size_t i = 0; i < queued; ++i) { queue[i].callback(answer(queue[i])); }
        queued = 0;
    }
};

// One knob each; everything else is EngineDefaults.
struct Defaults {
    static constexpr std::uint8_t address = 0x20;   // 5 ms, doubling, up to 1 s
};

struct FirstPause2ms {
    static constexpr std::uint8_t address      = 0x21;
    static constexpr auto         faultBackoff = 2ms;
};

struct Ceiling15ms {
    static constexpr std::uint8_t address             = 0x22;
    static constexpr auto         faultBackoffLongest = 15ms;
};

struct ResetOnAck {
    static constexpr std::uint8_t                 address = 0x23;
    static constexpr Kvasir::Engine::BackoffReset faultBackoffResetOn
      = Kvasir::Engine::BackoffReset::anyAck;
};

template<typename Config>
using Dev = Kvasir::I2C::Device<SimBus, Clock, ThreeStep, Config>;

Dev<Defaults>      doubling{};
Dev<FirstPause2ms> firstPause{};
Dev<Ceiling15ms>   capped{};
Dev<ResetOnAck>    everyAck{};

// The pauses the engine owes: faultBackoff, doubled per fault up to faultBackoffLongest; with anyAck the ACKs before
// each NAK start it over.
constexpr std::array<std::uint32_t,
                     nakedBringUps>
expectedMs(std::uint32_t first,
           std::uint32_t longest,
           bool          resetOnAck) {
    std::array<std::uint32_t, nakedBringUps> out{};
    std::uint32_t                            pause = first;
    for(auto& p : out) {
        p = pause;
        if(!resetOnAck) { pause = std::min(2 * pause, longest); }
    }
    return out;
}

static_assert(expectedMs(5,
                         1000,
                         false)
              == std::array<std::uint32_t,
                            6>{5,
                               10,
                               20,
                               40,
                               80,
                               160});
static_assert(expectedMs(5,
                         15,
                         false)
              == std::array<std::uint32_t,
                            6>{5,
                               10,
                               15,
                               15,
                               15,
                               15});
static_assert(expectedMs(5,
                         1000,
                         true)
              == std::array<std::uint32_t,
                            6>{5,
                               5,
                               5,
                               5,
                               5,
                               5});

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

// A measured pause is the knob's pause plus the main-loop turns that see the NAK and run the next step: under 2 ms.
template<typename D>
void judge(std::string_view                 what,
           Part const&                      part,
           D const&                         dev,
           std::array<std::uint32_t,
                      nakedBringUps> const& want) {
    bool good = part.pauses == nakedBringUps && dev.answering();
    for(std::size_t i = 0; i < nakedBringUps; ++i) {
        auto const us = part.pausesUs[i];
        good          = good && us >= want[i] * 1000U && us < want[i] * 1000U + 2000U;
    }
    UC_LOG_I(
      "BACKOFF|{}|pauses (us) {} {} {} {} {} {}|wanted (ms) {} {} {} {} {} {}|{} bring-ups, {} "
      "errors",
      what,
      part.pausesUs[0],
      part.pausesUs[1],
      part.pausesUs[2],
      part.pausesUs[3],
      part.pausesUs[4],
      part.pausesUs[5],
      want[0],
      want[1],
      want[2],
      want[3],
      want[4],
      want[5],
      dev.bringUps(),
      dev.errors());
    (good ? ok : fail) += 1;
    UC_LOG_I("BACKOFF|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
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
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "183_fault_backoff: four parts NAK the third step of their bring-up {} times, then answer",
      nakedBringUps);

    auto const       start  = Clock::now();
    bool             judged = false;
    HW::Every<Clock> blink{500ms};
    while(true) {
        doubling.turn();
        firstPause.turn();
        capped.turn();
        everyAck.turn();
        SimBus::turn();

        bool const allUp = doubling.answering() && firstPause.answering() && capped.answering()
                        && everyAck.answering();
        if(!judged && (allUp || Clock::now() - start > 5s)) {
            judged = true;
            judge("defaults: 5 ms, doubling to 1 s",
                  parts[0],
                  doubling,
                  expectedMs(5, 1000, false));
            judge("faultBackoff 2 ms", parts[1], firstPause, expectedMs(2, 1000, false));
            judge("faultBackoffLongest 15 ms", parts[2], capped, expectedMs(5, 15, false));
            judge("faultBackoffResetOn anyAck", parts[3], everyAck, expectedMs(5, 1000, true));
            UC_LOG_I("BACKOFF|DONE|ok={}|fail={}|up after {}",
                     ok,
                     fail,
                     std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start));
        }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
