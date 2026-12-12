// 84_critical_section: one counter, three writers - core 0's main loop, core 1, and a timer
// interrupt on core 0 - and not one increment lost, because every writer goes through
// Kvasir::criticalSection<Tag>. The same increments without it are counted alongside, to show what
// the section is for.
//
// What it shows
//   - Kvasir::criticalSection<Tag>(f) (kvasir/Atomic/CriticalSection.hpp): f runs with its data
//     excluded from everything else that uses the same tag, and its result is handed back. The tag
//     names the data, not the code
//   - the policy behind it, chosen per build: IrqMask on one core (PRIMASK), IrqMaskAndLock in a
//     multicore build like this one (PRIMASK, then a spinlock per tag), a std::mutex on the host
//   - the image's policy, a late hook: `template<> struct Kvasir::Atomic::CriticalSectionPolicy<
//     Kvasir::Tag::User> { using type = CountingPolicy; };` replaces the default for the
//     whole firmware. CountingPolicy is IrqMaskAndLock plus two counters per tag - how often the
//     section was entered, and how often the lock was already taken (by the other core) - and it
//     satisfies the CriticalSectionPolicyShape concept, which the header checks
//   - what the section costs, measured (ns per guarded increment) and read from the image (below)
//   - a SecondaryCore and TIMER0 shared by both cores, as 14_multicore sets them up
//
// What a guarded increment compiles to (84_critical_section_release.elf, `llvm-objdump -d`,
// guardedIncrement() and the Held constructor it calls; clang, -Os):
//
//   RP2350 (Cortex-M33)                     RP2040 (Cortex-M0+)
//     mrs   r1, primask ; cpsid i             mrs   r5, primask ; cpsid i       mask, keep the old state
//     ldaexb r3,[r0] ; strexb r4,r2,[r0]      bl    __atomic_exchange_1          test_and_set (the M0+
//     (loop until the store succeeds)                                            has no exclusives: the
//                                                                                shim's SIO spinlock)
//     lsls  r2, r3, #31 ; beq got-it          lsls  r0, r0, #31 ; beq got-it     was it free?
//     (taken: unmask, ++contended, lock() = the same again in a loop)
//     ldr ; adds #1 ; str                     ldr ; adds #1 ; str                ++entries, then ++counter:
//     ldr ; adds #1 ; str                     ldr ; adds #1 ; str                plain - the lock orders them
//     stlb  #0, [lock]                        dmb ; strb #0, [lock]              unlock()
//     msr   primask, r2 ; isb                 msr   primask, r1 ; isb            PRIMASK back as found
//   (the exit read from 84_critical_section_release_log.elf, step 139: Core::IrqState::restore())
//
// Judged by the device itself: `CRIT|DONE|rounds=5|ok=5|fail=0|...`.
#include "Board.hpp"
#include "Periodic.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <kvasir/Atomic/CriticalSection.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

// ---- the injected policy -------------------------------------------------------------------

// IrqMaskAndLock with two counters per tag, both written only while the tag's lock is held.
struct CountingPolicy {
    template<typename Tag>
    static inline Kvasir::Atomic::IrqSpinlock section{};

    template<typename Tag>
    static inline std::uint32_t entries = 0;

    template<typename Tag>
    static inline std::uint32_t contended = 0;   // the lock was taken when we came

    template<typename Tag>
    struct Held {
        Held() {
            if(!section<Tag>.try_lock()) {
                section<Tag>.lock();
                ++contended<Tag>;
            }
            ++entries<Tag>;
        }

        ~Held() { section<Tag>.unlock(); }

        Held(Held const&)            = delete;
        Held& operator=(Held const&) = delete;
    };

    template<typename Tag,
             typename F>
    [[gnu::always_inline]] static decltype(auto) run(F&& f) {
        Held<Tag> const held{};
        return std::forward<F>(f)();
    }

    // Wait for pred, then run f with no gap between the test and f.
    template<typename Tag,
             typename F,
             typename Pred>
    static decltype(auto) run(F&&    f,
                              Pred&& pred) {
        while(true) {
            Held<Tag> const held{};
            if(pred()) { return std::forward<F>(f)(); }
        }
    }
};

static_assert(Kvasir::Atomic::CriticalSectionPolicyShape<CountingPolicy>);

// The whole firmware's sections go through it from here on (one translation unit: nothing else
// could see a different one).
template<>
struct Kvasir::Atomic::CriticalSectionPolicy<Kvasir::Tag::User> {
    using type = CountingPolicy;
};

// ---- the board ------------------------------------------------------------------------------

// TIMER0: one counter for the chip, readable from both cores (HWConfigCommon.hpp).
using Clock = HW::TimerClock;

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

namespace {
// The data the section guards, and its tag.
struct CounterTag {};

std::uint32_t counter = 0;

// The same increments without a section: a load, an add and a store that the other two writers
// can come between. volatile only so that the compiler keeps every access; it does not make the
// increment atomic, which is the point.
std::uint32_t volatile unguarded = 0;

constexpr std::uint32_t perCore   = 100'000;   // increments by each core per round
constexpr std::uint32_t perIsr    = 2'000;     // increments by the alarm per round
constexpr auto          isrPeriod = 50us;
constexpr std::uint32_t rounds    = 5;

constexpr std::uint32_t expected = 2 * perCore + perIsr;

void guardedIncrement() {
    Kvasir::criticalSection<CounterTag>([] { ++counter; });
}

void unguardedIncrement() { unguarded = unguarded + 1; }

// core 0 -> core 1: the round to run (0: none yet); core 1 -> core 0: the round it finished
std::atomic<std::uint32_t> go{0};
std::atomic<std::uint32_t> core1Done{0};

// the alarm's increments still to do this round; written by main() before the alarm is armed,
// then by the ISR alone
std::atomic<std::uint32_t> isrRemaining{0};
Clock::time_point          nextAlarm{};

void onAlarm();
}   // namespace

using IsrAlarm = Kvasir::Timer::Alarm<Clock, 0, &onAlarm>;

namespace {
void onAlarm() {
    guardedIncrement();
    unguardedIncrement();
    auto const left = isrRemaining.load(std::memory_order_relaxed) - 1;
    isrRemaining.store(left, std::memory_order_relaxed);
    if(left != 0) {
        nextAlarm += isrPeriod;
        IsrAlarm::arm(nextAlarm);
    }
}
}   // namespace

[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main();

constexpr auto launchTimeoutMs = 2000;

using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, launchTimeoutMs>,
                                             Core1FaultHandler>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         IsrAlarm,
                                         Core1>;

// Core 1: wait for a round, run its increments, report.
[[noreturn]] [[KVASIR_CORE1_CODE]] void core1Main() {
    std::uint32_t done = 0;
    while(true) {
        auto const round = go.load(std::memory_order_acquire);
        if(round == done) { continue; }
        for(std::uint32_t i = 0; i < perCore; ++i) {
            guardedIncrement();
            unguardedIncrement();
        }
        done = round;
        core1Done.store(round, std::memory_order_release);
    }
}

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "84_critical_section: {} increments from each core and {} from an alarm every {}, {} "
      "rounds, core 1 running: {}",
      perCore,
      perIsr,
      isrPeriod,
      rounds,
      Core1::running());

    std::uint32_t ok   = 0;
    std::uint32_t fail = 0;
    std::uint32_t lost = 0;   // the unguarded counter's shortfall, all rounds

    for(std::uint32_t round = 1; round <= rounds; ++round) {
        // Nobody else writes while main() resets: core 1 waits for `go`, the alarm is not armed.
        counter   = 0;
        unguarded = 0;
        isrRemaining.store(perIsr, std::memory_order_relaxed);
        nextAlarm = Clock::now() + isrPeriod;
        IsrAlarm::arm(nextAlarm);
        go.store(round, std::memory_order_release);

        auto const t0 = Clock::now();
        for(std::uint32_t i = 0; i < perCore; ++i) {
            guardedIncrement();
            unguardedIncrement();
        }
        auto const core0Took = Clock::now() - t0;

        // A bounded wait for the other two writers: a halted core 1 must not hang core 0.
        Kvasir::Deadline<Clock> const deadline{2s};
        while(core1Done.load(std::memory_order_acquire) != round
              || isrRemaining.load(std::memory_order_relaxed) != 0)
        {
            if(deadline.expired()) { break; }
        }
        bool const finished = core1Done.load(std::memory_order_acquire) == round
                           && isrRemaining.load(std::memory_order_relaxed) == 0;

        auto const total = Kvasir::criticalSection<CounterTag>([] { return counter; });
        auto const plain = unguarded;
        lost += expected - plain;
        bool const good = finished && total == expected;
        if(good) {
            ++ok;
        } else {
            ++fail;
        }
        auto const perIncrement
          = std::chrono::duration_cast<std::chrono::nanoseconds>(core0Took) / perCore;
        UC_LOG_I(
          "CRIT|ROUND|{}|guarded={}|expected={}|{}|unguarded={} ({} lost)|core 0 took {} "
          "({} per guarded + unguarded increment)",
          round,
          total,
          expected,
          good ? std::string_view{"ok"} : std::string_view{"FAIL"},
          plain,
          expected - plain,
          std::chrono::duration_cast<std::chrono::microseconds>(core0Took),
          perIncrement);
    }

    // Read under the lock, like everything else the policy counts.
    auto const [entries, contended] = Kvasir::criticalSection<CounterTag>([] {
        return std::pair{CountingPolicy::entries<CounterTag>,
                         CountingPolicy::contended<CounterTag>};
    });
    UC_LOG_I("CRIT|DONE|rounds={}|ok={}|fail={}|entries={}|contended={}|unguarded_lost={}",
             rounds,
             ok,
             fail,
             entries,
             contended,
             lost);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
