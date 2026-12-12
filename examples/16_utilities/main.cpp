// 16_utilities: the SDK's heap-free containers and helpers, the things every firmware ends up
// needing next to the drivers. No hardware beyond the LED.
//
// What it shows
//   - Kvasir::StaticVector<T, N>: std::vector's interface on inline storage, so the
//     standard algorithms (std::ranges::fold_left here) work on it as they are
//   - Kvasir::StaticMap<K, V, N> and StaticSet<K, N>: fixed-capacity associative
//     containers with linear search, insertion order kept; a `constinit` one at namespace
//     scope (built by the compiler, no constructor at start-up)
//   - Kvasir::SaturatingValue<T, min, max>: a number that clamps instead of wrapping
//   - Kvasir::StaticString<N>: the same for text, loggable as a std::string_view
//   - Kvasir::StaticFunction<Sig, Size>: a callable with captures, no heap, no RTTI - what
//     the drivers store callbacks in
//   - Kvasir::Atomic::Queue<T, N>: the single-producer single-consumer ring between an ISR
//     and the loop (here both ends are the loop)
//   - Kvasir::RateLimiter<Clock>: a time-based log limiter with exponential backoff
//   - Kvasir::Nvic::InterruptGuard: a critical section, for the rare shared state that is
//     not an atomic
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <core_peripherals/SYSTICK.hpp>
#include <cstdint>
#include <functional>
#include <kvasir/Atomic/Queue.hpp>
#include <kvasir/Log/LogLimited.hpp>
#include <kvasir/Log/RateLimiter.hpp>
#include <kvasir/Register/RegisterFmt.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/SaturatingValue.hpp>
#include <kvasir/Util/StaticFunction.hpp>
#include <kvasir/Util/StaticMap.hpp>
#include <kvasir/Util/StaticSet.hpp>
#include <kvasir/Util/StaticString.hpp>
#include <kvasir/Util/StaticVector.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
// A queue of events, the shape a driver's ISR-to-loop hand-over usually has. Nothing in this
// example runs in an interrupt -- these three are at namespace scope to show that shape
// rather than because this file needs it. A driver's own state would be a local or a member;
// see the port in i2c_testing and defender_display.
enum class Event : std::uint8_t { tick, button, overflow };

Kvasir::Atomic::Queue<Event, 8> events{};

// Written under the InterruptGuard in the loop, as shared state that is not an atomic would
// be. Nothing else touches it here - there is no ISR in this example - so the guard shows
// the shape of a critical section, not a need.
std::uint32_t                              sharedCounter = 0;
Kvasir::StaticFunction<std::uint32_t(), 8> onTick{};

// What the consumer has taken off the queue, per kind. `constinit`: the compiler builds the table, so no constructor
// runs for it at start-up - it is valid and empty before main, also to code that runs ahead of the static
// constructors. StaticMap stores std::pair, a non-trivial element, and is constinit all the same.
constinit Kvasir::StaticMap<Event, std::uint32_t, 3> eventsSeen{};

// The loop's rhythm: a tick every Period; every ButtonEvery-th tick is a "button"; out of every
// StallEvery ticks the consumer stalls for StallTicks in a row, from StallFrom on (ticks 41..70
// of each hundred) - longer than the queue holds, so it overflows and the limiter has a storm to
// thin out; every ReportEvery-th tick a status line.
constexpr auto          period      = 100ms;
constexpr std::uint32_t buttonEvery = 10;
constexpr std::uint32_t stallEvery  = 100;
constexpr std::uint32_t stallFrom   = 41;
constexpr std::uint32_t stallTicks  = 30;
constexpr std::uint32_t reportEvery = 100;
static_assert(stallTicks > events.max_size(),
              "a stall must outlast the queue, or nothing overflows");
static_assert(stallFrom + stallTicks <= stallEvery);

constexpr bool consumerStalls(std::uint32_t tick) {
    std::uint32_t const phase = tick % stallEvery;
    return phase >= stallFrom && phase < stallFrom + stallTicks;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("16_utilities: containers and helpers, no heap anywhere; a tick every {}", period);
    // A register as a log argument: read when the line is made, every field on its own line, an
    // enumerated field by its value's name (one loop over the register's field table).
    UC_LOG_I("the SysTick control register: {}", Kvasir::Peripheral::SYSTICK::Registers<>::CSR{});
    // The same register as flags: the names of the set single-bit fields on one line, each a
    // catalog id (Printer::bitflags under the formatter). countflag is masked: it reads 1 when the
    // counter wrapped since the line above, which this example cannot promise either way.
    using Csr = Kvasir::Peripheral::SYSTICK::Registers<>::CSR;
    UC_LOG_I("the SysTick control flags: {}",
             Kvasir::Register::Flags<Csr>{static_cast<Csr::Addr::RegType>(
               apply(read(Csr::FULLREGISTER)) & ~Csr::countflag.mask)});

    // StaticVector: capacity is a template parameter, the interface is std::vector's, so the
    // standard algorithms take it as a range.
    Kvasir::StaticVector<std::uint32_t, 8> squares{};
    for(std::uint32_t i = 1; squares.size() < squares.capacity(); ++i) { squares.push_back(i * i); }
    UC_LOG_I("squares: {} of {} used, sum {}, last {}",
             squares.size(),
             squares.capacity(),
             std::ranges::fold_left(squares, std::uint32_t{0}, std::plus{}),
             squares.back());
    // try_push_back is std::inplace_vector's spelling: on a full vector it refuses with nullptr
    // instead of asserting.
    UC_LOG_I("squares: try_push_back on a full vector refused: {}",
             squares.try_push_back(81U) == nullptr);
    squares.pop_back();

    // StaticMap / StaticSet: fixed capacity, linear search, insertion order kept; insert()
    // returns whether the key was new, as std::map's does. A full one asserts.
    Kvasir::StaticMap<Event, std::uint32_t, 3> perEvent{};
    perEvent[Event::tick] += 5;
    perEvent[Event::button] += 1;
    Kvasir::StaticSet<std::uint32_t, 4> const seenSquares{squares[0], squares[1], squares[0]};
    UC_LOG_I("map: {} kinds, {} ticks; set: {} distinct of 3 inserted, contains 4: {}",
             perEvent.size(),
             perEvent.at(Event::tick),
             seenSquares.size(),
             seenSquares.contains(4));

    // SaturatingValue: arithmetic that stops at the limits instead of wrapping, for a
    // level, a retry count, a gain.
    Kvasir::SaturatingValue<std::uint8_t, 0, 100> level{95};
    level += 10;   // 100, not 105
    --level;
    UC_LOG_I("saturating: 95 + 10 - 1 = {} of at most 100", level.value());

    // StaticString: a fixed buffer that converts to std::string_view, which is what the
    // log takes.
    Kvasir::StaticString<32> name{"example "};
    for(char const c : std::string_view{"sixteen"}) { name.push_back(c); }
    UC_LOG_I("name: '{}' ({} of {} chars)", std::string_view{name}, name.size(), name.capacity());

    // StaticFunction: a lambda with captures stored inline. Captures must be trivially
    // copyable and fit `Size` bytes; a driver's callback storage (DMA's
    // callbackFunctionSize, the I2C queue's CallbackSize) is exactly this.
    std::uint32_t base = 1000;
    onTick             = [base]() -> std::uint32_t { return base + sharedCounter; };

    // RateLimiter<Clock>: exponential backoff on the wall clock (1 s, 2 s, 4 s ... between
    // lines), every line carrying the number that were dropped. A `key` distinguishes kinds
    // of fault: a new kind is shown once even inside a storm.
    Kvasir::RateLimiter<Clock> limiter{};

    HW::Every<Clock> every{period};
    std::uint32_t    tick     = 0;
    bool             overflow = false;

    while(true) {
        if(every.due()) {
            ++tick;

            // Producer side: push, and note an overflow instead of losing it silently. The
            // default overflow policy asserts; OverflowPolicyIgnore is the other option.
            if(events.size() < events.max_size()) {
                events.push(tick % buttonEvery == 0 ? Event::button : Event::tick);
            } else {
                overflow = true;
            }

            // A critical section around state that is not atomic. Core::IrqGuard masks every
            // interrupt on this core for the guard's lifetime (PRIMASK back as found at its end);
            // Nvic::InterruptGuard<Index<N>> masks only that line.
            {
                Kvasir::Core::IrqGuard const guard{};
                ++sharedCounter;
            }

            // Consumer side: it stalls for a stretch longer than the queue holds, the producer
            // notes each event it cannot push, and the limiter below thins those lines out.
            if(!consumerStalls(tick)) {
                Event e{};
                while(events.popInto(e)) {
                    ++eventsSeen[e];
                    if(e == Event::button) {
                        apply(toggle(HW::Pin::led{}));
                        UC_LOG_I("button event at tick {}, onTick() = {}", tick, onTick());
                    }
                }
            }

            if(overflow) {
                overflow = false;
                KVASIR_LOG_LIMITED(limiter.allow(Kvasir::rateLimitKey(Event::overflow)),
                                   UC_LOG_W,
                                   "event queue overflowed at tick {}",
                                   tick);
            }

            if(tick % reportEvery == 0) {
                UC_LOG_I(
                  "tick {}: sharedCounter {}, queue holds {}, squares now {} entries, taken {} "
                  "ticks {} buttons",
                  tick,
                  sharedCounter,
                  events.size(),
                  squares.size(),
                  eventsSeen.at(Event::tick),
                  eventsSeen.at(Event::button));
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
