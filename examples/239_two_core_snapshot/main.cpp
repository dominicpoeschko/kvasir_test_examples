// 239_two_core_snapshot: core 0 publishes a struct over and over, core 1 takes the newest one it can
// get. Neither waits for the other, no copy is ever torn, and the time stamp core 0 put in means the
// same on core 1.
//
// What it shows
//   - Kvasir::Atomic::Seqlock<T>: a mailbox for the latest value. publish() never waits; a reader
//     whose copy was overtaken by a publish sees that and copies again. Two of them here: core 0's
//     snapshots, and core 1's counts on the way back - one writer each
//   - tryRead(out, attempts), the bounded read, for a writer on the other core: that core can stop
//     in the middle of a publish (a fault, a breakpoint) and read() would then spin for ever
//   - reset() from a SecondaryCore's primaryPrepare(): a mailbox core 1 writes is made fresh before
//     core 1 starts, whatever a core stopped in mid-publish left in it
//   - the same snapshot handed over as plain words next to it: how often a copy without the Seqlock
//     is a mixture of two snapshots
//   - Kvasir::Multicore::ClockSync<Reference, Target>: each core has a SysTick of its own, started at
//     its own time. At launch core 1 meets core 0 and takes over its epoch; from then on both read
//     the same time, to a fraction of a microsecond (HW::TimerClock, the chip-wide clock of
//     14_multicore, needs none of this but counts whole microseconds)
//   - what proves it: the age of a snapshot when core 1 first sees it, core 1's time minus core 0's.
//     Two clocks that are apart make it negative or far too large
//
// Judged by the device itself: `SNAPSHOT|DONE|rounds=5|ok=5|fail=0`.
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Atomic/Seqlock.hpp>
#include <kvasir/Multicore/ClockSync.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

// ---- the clocks -----------------------------------------------------------------------------

// TIMER0: the log's clock in a two-core build, and the one the launch and the rounds are timed on.
using Clock = HW::TimerClock;

// Core 1's own SysTick. `synchronised` gives it the epoch ClockSync writes.
struct Core1SystickConfig {
    static constexpr auto clockBase      = Kvasir::Systick::useProcessorClock;
    static constexpr auto clockSpeed     = HW::clockSpeedValue;
    static constexpr auto minOverrunTime = std::chrono::years(15);
    static constexpr bool synchronised   = true;
};

using Core0Systick = HW::SystickClock;
using Core1Systick = Kvasir::Systick::SystickClockBase<Core1SystickConfig>;
using ClockSync    = Kvasir::Multicore::ClockSync<Core0Systick, Core1Systick>;

// One cycle of the core clock, on both cores. The two clocks are two types, so their time points
// do not mix: what crosses the cores is the time since the epoch they share.
using Ticks = Core0Systick::duration;
static_assert(std::is_same_v<Ticks,
                             Core1Systick::duration>);

// ---- core 0 -> core 1 -----------------------------------------------------------------------

/// `check` is made from the other fields, so a mixture of two snapshots does not fit it.
struct Snapshot {
    std::uint32_t                 seq{};
    std::uint32_t                 check{};
    Ticks                         at{};   // core 0's SysTick, just before the publish
    std::array<std::uint32_t, 16> values{};
};

using Words = std::array<std::uint32_t, sizeof(Snapshot) / sizeof(std::uint32_t)>;
static_assert(std::has_unique_object_representations_v<Snapshot>
                && sizeof(Words) == sizeof(Snapshot),
              "Unprotected hands a Snapshot over as whole words: no padding");

namespace {
[[nodiscard]] constexpr std::uint32_t checkOf(Snapshot s) {
    s.check         = 0;
    std::uint32_t h = 0x811C'9DC5U;   // FNV-1a's constants, a word at a time
    for(std::uint32_t const w : std::bit_cast<Words>(s)) { h = (h ^ w) * 0x0100'0193U; }
    return h;
}

/// The hand-over without a Seqlock, for comparison: every word arrives whole, but nothing says
/// that they belong together.
struct Unprotected {
    std::array<std::atomic<std::uint32_t>, std::tuple_size_v<Words>> words{};

    void publish(Snapshot const& s) {
        auto const from = std::bit_cast<Words>(s);
        for(std::size_t i = 0; i < from.size(); ++i) {
            words[i].store(from[i], std::memory_order_relaxed);
        }
    }

    [[nodiscard]] Snapshot read() const {
        Words to{};
        for(std::size_t i = 0; i < to.size(); ++i) {
            to[i] = words[i].load(std::memory_order_relaxed);
        }
        return std::bit_cast<Snapshot>(to);
    }
};

Kvasir::Atomic::Seqlock<Snapshot> snapshot{};
Unprotected                       unprotected{};

// ---- core 1 -> core 0 -----------------------------------------------------------------------

/// What core 1 saw since it started; it publishes them after every read.
struct Counts {
    std::uint32_t whole{};             // tryRead() succeeded and the check fits
    std::uint32_t torn{};              // it succeeded and the check does not fit: never
    std::uint32_t busy{};              // a publish came into every attempt: the old one is kept
    std::uint32_t unprotectedTorn{};   // the same check on the copy without a Seqlock
    // the age of a snapshot when core 1 first sees it; 1 s: none seen yet
    Ticks freshest{1s};
    Ticks oldest{};
};

Kvasir::Atomic::Seqlock<Counts> counts{};

/// More than a running writer ever needs: a publish is much shorter than the time to the next.
constexpr unsigned readAttempts = 256;
}   // namespace

/// Core 0 runs this before it launches core 1: the one moment nobody writes `counts`.
struct Core1State {
    static void primaryPrepare() { counts.reset(); }
};

[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main();

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

constexpr auto launchTimeoutMs = 2000;

// Core 1's SysTick before ClockSync: it has to count when the two cores meet.
using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, launchTimeoutMs>,
                                             Core1FaultHandler,
                                             Core1Systick,
                                             ClockSync,
                                             Core1State>;

// Core 0's SysTick before Core1, for the same reason; Startup refuses the other order.
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Core0Systick,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Core1>;

// Core 1: read, check, tell.
[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main() {
    Counts        c{};
    std::uint32_t lastSeq = 0;
    while(true) {
        Snapshot s{};
        if(!snapshot.tryRead(s, readAttempts)) {
            ++c.busy;
        } else if(s.seq != 0) {   // 0: nothing published yet
            auto const now = Core1Systick::now().time_since_epoch();
            if(s.check != checkOf(s)) {
                ++c.torn;
            } else {
                ++c.whole;
                if(s.seq != lastSeq) {
                    lastSeq    = s.seq;
                    c.freshest = std::min(c.freshest, now - s.at);
                    c.oldest   = std::max(c.oldest, now - s.at);
                }
            }
        }

        auto const u = unprotected.read();
        if(u.seq != 0 && u.check != checkOf(u)) { ++c.unprotectedTorn; }

        counts.publish(c);
    }
}

namespace {
/// Core 0 publishes one after the other for `length`, as fast as it can: the most a reader can
/// meet.
void publishFor(std::chrono::milliseconds length,
                std::uint32_t&            seq) {
    Kvasir::Deadline<Clock> const end{length};
    while(!end.expired()) {
        ++seq;
        Snapshot s{.seq = seq, .at = Core0Systick::now().time_since_epoch()};
        for(std::size_t i = 0; i < s.values.size(); ++i) {
            s.values[i] = seq * static_cast<std::uint32_t>(i + 1);
        }
        s.check = checkOf(s);
        snapshot.publish(s);
        unprotected.publish(s);
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

constexpr std::uint32_t rounds      = 5;
constexpr auto          roundLength = 1s;
/// A round in which core 1 read less than this proves nothing.
constexpr std::uint32_t enoughReads = 1000;
/// The freshest snapshot is as old as its check, its publish and core 1's copy take, microseconds.
/// Without ClockSync it would seem to come from the future: core 1's SysTick started later.
constexpr auto freshWithin = 200us;

[[nodiscard]] constexpr auto inNanoseconds(Ticks t) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(t);
}
}   // namespace

int main() {
    HW::logBoardBanner();
    Ticks const uncertainty{ClockSync::uncertainty()};
    UC_LOG_I(
      "239_two_core_snapshot: {} bytes a snapshot, core 1 running: {}, clocks synchronised: {} "
      "to within {}",
      sizeof(Snapshot),
      Core1::running(),
      ClockSync::synchronised(),
      inNanoseconds(uncertainty));

    std::uint32_t ok   = 0;
    std::uint32_t fail = 0;
    std::uint32_t seq  = 0;
    Counts        seen{};   // the newest counts read whole
    for(std::uint32_t round = 1; round <= rounds; ++round) {
        publishFor(roundLength, seq);

        // a failed read leaves garbage behind: `seen` keeps the counts before it
        Counts        c{};
        std::uint32_t reads = 0;
        if(counts.tryRead(c, readAttempts)) {
            reads = c.whole - seen.whole;
            seen  = c;
        }
        // core 1 saw it after it was made, as exactly as the two clocks met, and not long after
        bool const oneTime = ClockSync::synchronised() && seen.freshest >= -uncertainty
                          && seen.freshest < freshWithin;
        bool const good    = reads >= enoughReads && seen.torn == 0 && oneTime;
        if(good) {
            ++ok;
        } else {
            ++fail;
        }
        UC_LOG_I(
          "SNAPSHOT|ROUND|{}|{}|published={}|whole={}|torn={}|busy={}|unprotected torn={}|age "
          "when first seen {} to {}",
          round,
          good ? std::string_view{"ok"} : std::string_view{"FAIL"},
          seq,
          seen.whole,
          seen.torn,
          seen.busy,
          seen.unprotectedTorn,
          inNanoseconds(seen.freshest),
          inNanoseconds(seen.oldest));
    }
    UC_LOG_I("SNAPSHOT|DONE|rounds={}|ok={}|fail={}", rounds, ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
