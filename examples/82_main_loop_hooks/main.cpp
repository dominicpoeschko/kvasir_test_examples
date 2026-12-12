// 82_main_loop_hooks: a main loop that calls no driver by name. Every peripheral that needs a turn
// of the loop says so in its own type (`using Extends = Extend<Hook::MainLoop, &turn>`), and the
// loop runs them all with one line, `Startup::run<Kvasir::Hook::MainLoop>()`, in Startup-list order.
//
// What it shows
//   - Kvasir::Hook::MainLoop and Startup::run<Hook>() (kvasir/Port/Extends.hpp): a fold of direct
//     calls over every listed entry's Extends, in list order - the same code as the hand-written
//     calls, without the list of them in main()
//   - who is on the hook here: StackProtector (the SDK's), the queued I2C bus (HW::I2cBus,
//     I2CQueued.hpp declares its turn()), and two example-local drivers: Heartbeat (blinks the
//     LED from its own Kvasir::Deadline) and Prober (an I2C probe every ProbePeriod, with a
//     Kvasir::Deadline as its own timeout on top of the bus driver's)
//   - list order is call order: Prober is listed after the bus, so in each turn the bus has run its
//     timeouts before Prober looks at its result; every turn checks the order from stamps the two
//     local drivers leave
//   - the loop calls none of them by hand: each counts its turns, and the counts must equal the
//     loop's own (a driver called by hand as well would count twice)
//   - Kvasir::Deadline (kvasir/Util/Periodic.hpp): a one-shot, stopped until armed, `due()` true
//     once when it expires
//
// Judged by the device itself: `HOOKS|DONE|...|ok=4|fail=0` after RunFor.
#include "Board.hpp"
#include "Buses.hpp"
#include "Periodic.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// The board's I2C header, 400 kHz, the defaults of HW::I2cBus. Its turn() (timeouts, the
// stuck-bus recovery) is on the MainLoop hook: listing the bus is all it takes.
using I2c = HW::I2cBus<Clock>;

namespace {
// Each local driver writes the next stamp when it runs; the loop resets the counter before the
// hook. The stamps show the order the hook ran them in.
std::uint32_t stamp = 0;

constexpr auto blinkPeriod = 250ms;
constexpr auto probePeriod = 200ms;
// What Prober waits for a callback before it gives the probe up. The bus driver times a one-byte
// read out after about 10 ms and calls back with `failed`; this deadline is the backstop for a
// callback that never comes at all (a bus whose recovery never ends leaves the request queued).
constexpr auto probeTimeout = 50ms;
static_assert(probeTimeout < probePeriod,
              "a probe is concluded before the next one is due");

// An address nothing on the bench answers to by default (BMP280's alternative one): the probe's
// result is whatever the bus says, NAK on an empty bus with pull-ups.
constexpr std::uint8_t probeAddress = 0x77;

constexpr auto runFor = 3s;
}   // namespace

// ---- two example-local drivers ------------------------------------------------------------

// Blinks the LED. Its timer is a Deadline, default-constructed stopped (it reads no clock during
// static initialisation), armed on the first turn.
struct Heartbeat {
    static inline std::uint32_t           turns = 0;
    static inline std::uint32_t           ranAt = 0;
    static inline Kvasir::Deadline<Clock> next{};

    static void turn() {
        ++turns;
        ranAt = ++stamp;
        if(next.isStopped()) { next.restart(blinkPeriod); }
        if(next.due()) {
            apply(toggle(HW::Pin::led{}));
            next.restart(blinkPeriod);
        }
    }

    using Extends = Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &Heartbeat::turn>;
};

// A probe of ProbeAddress every ProbePeriod on the queued bus. The callback (I2C interrupt) only
// records into one word; this turn(), a loop turn later, reads it - or gives up when its Deadline
// expires first.
struct Prober {
    static inline std::uint32_t turns     = 0;
    static inline std::uint32_t ranAt     = 0;
    static inline std::uint32_t submitted = 0;
    static inline std::uint32_t answered  = 0;
    static inline std::uint32_t acked     = 0;
    static inline std::uint32_t timedOut  = 0;

    static inline Kvasir::Deadline<Clock> timeout{};     // armed while a probe is in flight
    static inline Kvasir::Deadline<Clock> nextProbe{};   // armed between probes
    static inline std::byte               scratch{};     // the byte the read lands in

    // 0 while a probe is in flight, the Result + 1 once the callback has run (08_i2c_scan's word)
    static inline std::atomic<std::uint32_t> result{0};

    static constexpr std::uint32_t encode(I2c::Result r) {
        return static_cast<std::uint32_t>(std::to_underlying(r)) + 1U;
    }

    static void turn() {
        ++turns;
        ranAt          = ++stamp;
        auto const now = Clock::now();

        if(timeout.armed(now)) {
            auto const word = result.load(std::memory_order_acquire);
            if(word == 0) { return; }
            timeout.stop();
            ++answered;
            if(word == encode(I2c::Result::ok)) { ++acked; }
            nextProbe.restart(probePeriod, now);
            return;
        }
        if(timeout.due(now)) {
            ++timedOut;
            UC_LOG_W("probe {}: no callback within {}", submitted, probeTimeout);
            nextProbe.restart(probePeriod, now);
            return;
        }
        if(nextProbe.isStopped() || nextProbe.due(now)) {
            result.store(0, std::memory_order_relaxed);
            I2c::Request const req{
              .address     = probeAddress,
              .receiveData = std::span<std::byte>{&scratch, 1},
              .callback
              = [](I2c::Result r) { result.store(encode(r), std::memory_order_release);         }
            };
            if(I2c::submit(req)) {
                ++submitted;
                timeout.restart(probeTimeout, now);
            } else {
                nextProbe.restart(probePeriod, now);   // queue full: try again later
            }
        }
    }

    using Extends = Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &Prober::turn>;
};

// List order is hook order: StackProtector, Heartbeat, the bus, Prober.
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Heartbeat,
                                         I2c,
                                         Prober>;

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "82_main_loop_hooks: Heartbeat every {}, an I2C probe of {:#04x} every {} (timeout {}), "
      "verdict after {}",
      blinkPeriod,
      probeAddress,
      probePeriod,
      probeTimeout,
      runFor);

    std::uint32_t loopTurns   = 0;
    std::uint32_t orderErrors = 0;
    bool          reported    = false;

    Kvasir::Deadline<Clock> verdict{runFor};

    while(true) {
        stamp = 0;
        // Every MainLoop function of the list, in list order. Nothing below calls a turn() by
        // name - StackProtector::turn() included.
        Startup::run<Kvasir::Hook::MainLoop>();
        ++loopTurns;

        // Heartbeat is listed before Prober, so it ran first.
        if(Heartbeat::ranAt != 1 || Prober::ranAt != 2) { ++orderErrors; }

        if(!reported && verdict.due()) {
            reported = true;

            std::uint32_t ok    = 0;
            std::uint32_t fail  = 0;
            auto const    check = [&](bool good, std::string_view what) {
                if(good) {
                    ++ok;
                } else {
                    ++fail;
                    UC_LOG_E("HOOKS|FAIL|{}", what);
                }
            };
            check(Heartbeat::turns == loopTurns, "Heartbeat's turns differ from the loop's");
            check(Prober::turns == loopTurns, "Prober's turns differ from the loop's");
            check(orderErrors == 0, "a turn ran the drivers out of list order");
            // the probe in flight at the verdict is neither answered nor timed out yet
            auto const concluded = Prober::answered + Prober::timedOut;
            check(Prober::submitted != 0 && Prober::submitted - concluded <= 1,
                  "a probe was neither answered nor timed out");

            UC_LOG_I(
              "HOOKS|DONE|turns={}|heartbeat={}|prober={}|order_errors={}|probes={}|"
              "answered={}|acked={}|timeouts={}|ok={}|fail={}",
              loopTurns,
              Heartbeat::turns,
              Prober::turns,
              orderErrors,
              Prober::submitted,
              Prober::answered,
              Prober::acked,
              Prober::timedOut,
              ok,
              fail);
        }
    }
}

template struct Kvasir::Startup::Start<Startup>;
