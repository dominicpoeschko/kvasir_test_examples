// 43_clock_resus: the system clock dies and comes back. Every five seconds the example
// powers down the system PLL, which stops clk_sys; the clock block's resuscitation logic
// notices within 255 reference cycles (21 us), switches clk_sys to the crystal and raises
// the clocks interrupt, whose handler rebuilds the clock tree from RAM and verifies it with
// the frequency counter before the flash goes back to full speed. The second time a fault
// outlasts the event: the handler's repair fails, the board runs on the crystal, and the
// main loop's retry repairs the clock once the fault has gone. pico-examples'
// clocks/hello_resus. Judges itself: RESUS|CHECK|..., then RESUS|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Startup::RamVectorTable<> (kvasir/StartUp/RamVectorTable.hpp): the vector
//     table copied to RAM, VTOR pointed at it. Without it the resus interrupt's own vector
//     fetch reads the flash at the wrong timing and the chip locks up; Resus claims it, so
//     leaving it out is a build error. Kvasir::isFlashBinary() still says "flash": it asks where
//     the image's table is linked, not where VTOR points
//   - Kvasir::Clocks::Resus<ClockSettings, TimeClock, Config> (chip/rp_common/ClockOutput.hpp):
//     the detector with its timeout (checked against Resus::MaxTimeout), the handler (flash
//     timing for 12 MHz first, clk_sys on clk_ref, release, coreClockInit, verify, timing
//     back), Config::onResus(bool) from the interrupt, report() for the log
//   - a failed repair is no latch: Resus::turn(), a Hook::MainLoop entry, retries it on a
//     doubling pause (100 ms, 200 ms, 400 ms, ... on TimeClock, here the TIMER: it counts
//     clk_ref, so the pauses stay true while clk_sys is slow) until the verify passes, then the
//     flash timing goes back; report() counts the retries and the recoveries. A retry waits for
//     the crystal and the PLLs with interrupts on (DefaultClockSettings::startSources) and masks
//     them only for the switch, the frequency count and the flash timing (switchToSources): the
//     loop measures how long interrupts stayed masked per retry (a SysTick count no longer than
//     a millisecond, where the 132c retry masked them ~50 ms for a PLL that did not lock)
//   - the failure is a PLL that does not lock: while `repairBlocked` is set, the ClockSettings the
//     Resus runs starts a DMA channel (HW::ClockSaboteur) that keeps PLL_SYS powered down during the
//     handler's clock init, whose bounded lock wait gives up (chip/rp_common/clock_config.hpp) - clk_sys
//     stays on the crystal, report().initResult says "PLL_SYS did not lock", the verify refuses - and
//     leaves it running, so the main loop's retries fail too; the example stops it 1 s later
//   - Config::panicOnFailure (not set here): a repair the verify refuses ends in
//     Panic::Cause::clockFailure instead, so the reboot brings the clocks up from the start
//   - the frequency counter is shared with the resus handler: while the Resus is armed the
//     loop measures with Fc::measureGuarded(), which masks interrupts for the count, so a
//     resus cannot cut into a measurement and leave FC0 half used by both
//   - the cost: SysTick counts the 12 MHz clock while clk_sys runs on it, so the example's own
//     timestamps (and its SysTick schedule) fall behind meanwhile; the TIMER does not
#include "AssertMessage.hpp"
#include "Board.hpp"
#include "ClockSaboteur.hpp"
#include "Periodic.hpp"

#include <atomic>
#include <chip/rp_common/ClockOutput.hpp>
#include <chip/rp_common/SerialNumber.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/RamVectorTable.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
std::atomic<std::uint32_t> lastEvent{0};   // the handler's event count when it last ran
// the injected fault (RepairClockSettings below): while set, every repair fails
std::atomic<bool> repairBlocked{false};

// How often the PLL is broken, and how long the loop then stands still so the log shows the
// order of events (the resus itself fires within microseconds).
constexpr auto period     = 5s;
constexpr auto settleTime = 10ms;
// event 2's fault outlasts it by this much (on the TIMER): the retries 100, 300 and 700 ms
// after it fail, the one at 1.5 s finds the fault gone
constexpr auto          blockTime  = 1s;
constexpr std::uint32_t blockEvent = 2;
constexpr std::uint32_t events     = 3;

// Kill the system PLL: every power-down bit set. clk_sys is running from it, so this is
// the end of the system clock until the resus switches it over. PllSys is the chip
// package's name for the PLL that feeds clk_sys (clock_config.hpp).
void breakSystemPll() {
    using PLL = Kvasir::Clocks::PllSys;
    apply(set(PLL::PWR::pd), set(PLL::PWR::vcopd), set(PLL::PWR::postdivpd), set(PLL::PWR::dsmpd));
}

}   // namespace

// The DMA channel that keeps PLL_SYS powered down during a blocked repair: no callbacks, so its start and abort are
// register writes (the repair runs in the resus handler and in turn(), interrupts masked).
struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 0;
    static constexpr auto isrPriority          = 3;
};

using Dma      = Kvasir::DMA::DmaBase<DmaConfig>;
using Saboteur = HW::ClockSaboteur<Dma, Dma::Channel::ch0>;

namespace {
// The channel that keeps PLL_SYS down, started by the blocked repair (in the resus handler) and stopped by main once
// the fault is over
Saboteur::Sabotage sabotage{};
std::atomic<bool>  sabotaging{false};

// The clock init the Resus handler runs for a repair (its step 4): the boot's, and while repairBlocked is set with
// PLL_SYS kept powered down by the saboteur, which it starts and leaves running - the lock wait gives up at
// Chip::PllLockBound and leaves clk_sys on clk_ref = the crystal, which the verify refuses (clk_sys not on its aux/PLL
// input), and the main loop's retries (DefaultClockSettings::startSources) find PLL_SYS down as well. Startup's own
// clock init is HW::ClockSettings' (the list names it): this one runs only after boot, from the Resus.
struct RepairClockSettings : HW::ClockSettings {
    static void coreClockInit() {
        if(repairBlocked.load(std::memory_order_relaxed)
           && !sabotaging.load(std::memory_order_relaxed))
        {
            sabotage = Saboteur::breakPllSys();
            sabotaging.store(true, std::memory_order_relaxed);
        }
        HW::ClockSettings::coreClockInit();
    }
};

// A 1 ms TIMER alarm whose handler keeps the longest gap between two of its calls while `gapWatch` is set: how long
// interrupts stayed masked while the retries run (the TIMER counts clk_ref = the crystal then)
std::atomic<bool>          gapWatch{false};
std::atomic<std::uint32_t> lastTickUs{0};
std::atomic<std::uint32_t> longestGapUs{0};
void                       onTick();
}   // namespace

using TickAlarm = Kvasir::Timer::Alarm<HW::TimerClock, 0, &onTick>;

namespace {
void onTick() {
    auto const now
      = static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                     HW::TimerClock::now().time_since_epoch())
                                     .count());
    if(gapWatch.load(std::memory_order_relaxed)) {
        auto const gap = now - lastTickUs.load(std::memory_order_relaxed);
        if(gap > longestGapUs.load(std::memory_order_relaxed)) {
            longestGapUs.store(gap, std::memory_order_relaxed);
        }
    }
    lastTickUs.store(now, std::memory_order_relaxed);
    TickAlarm::armIn(std::chrono::milliseconds{1});
}
}   // namespace

namespace HW {
struct ResusConfig {
    static constexpr auto timeout     = 255;   // clk_ref cycles before the switch (the maximum)
    static constexpr auto isrPriority = 1;

    // From the interrupt, after the repair: a flag for the loop, nothing slower.
    static void onResus(bool) { lastEvent.fetch_add(1, std::memory_order_relaxed); }
};
}   // namespace HW

using RamVectors = Kvasir::Startup::RamVectorTable<>;
using Resus      = Kvasir::Clocks::Resus<RepairClockSettings, HW::TimerClock, HW::ResusConfig>;
using Fc         = Kvasir::Clocks::FrequencyCounter<HW::crystalSpeed>;

// The timeout field is eight bits; the driver refuses more, and this says the number.
static_assert(HW::ResusConfig::timeout <= Resus::maxTimeout,
              HW::msg("the resus timeout is ",
                      HW::ResusConfig::timeout,
                      " clk_ref cycles; the register holds at most ",
                      Resus::maxTimeout));

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::TimerClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         RamVectors,
                                         Dma,
                                         TickAlarm,
                                         Resus>;

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("RESUS|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

constexpr std::uint32_t wantKhz = static_cast<std::uint32_t>(HW::clockSpeedValue / 1000);

bool atFullSpeed(std::uint32_t khz) {
    return khz > wantKhz - wantKhz / 100U && khz < wantKhz + wantKhz / 100U;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "43_clock_resus: resus armed (timeout {} clk_ref cycles), vector table in RAM: {}, "
      "flash image: {}; breaking the system PLL every {}",
      HW::ResusConfig::timeout,
      RamVectors::active(),
      Kvasir::isFlashBinary(),
      period);
    // The Resus is armed from Startup on, so every measurement here is the guarded one:
    // the handler uses FC0 too, and an interrupt in the middle of a count would leave the
    // two of them sharing the counter.
    UC_LOG_I("clk_sys {} kHz, clk_ref {} kHz (frequency counter)",
             Fc::measureGuarded(Kvasir::Clocks::Source::clkSys).khz,
             Fc::measureGuarded(Kvasir::Clocks::Source::clkRef).khz);

    TickAlarm::armIn(std::chrono::milliseconds{1});

    // The first break one period in, so the log shows the clocks healthy first.
    HW::Every<Clock>           tick{period, Clock::now() + period};
    std::uint32_t              seen       = 0;
    std::uint32_t              breaks     = 0;
    std::uint32_t              recoveries = 0;
    HW::TimerClock::time_point unblockAt{};
    bool                       done = false;

    while(true) {
        if(tick.due() && breaks != events) {
            ++breaks;
            if(breaks == blockEvent) {
                repairBlocked.store(true, std::memory_order_relaxed);
                UC_LOG_I("a fault that outlasts the event: every repair fails for {}", blockTime);
            }
            apply(set(HW::Pin::led{}));
            UC_LOG_I("powering the system PLL down");
            breakSystemPll();
            Clock::delay(settleTime);
            apply(clear(HW::Pin::led{}));
            if(breaks == blockEvent) { unblockAt = HW::TimerClock::now() + blockTime; }
        }

        if(repairBlocked.load(std::memory_order_relaxed)
           && unblockAt != HW::TimerClock::time_point{} && HW::TimerClock::now() >= unblockAt)
        {
            gapWatch.store(false, std::memory_order_relaxed);
            auto const r = Resus::report();
            judge(r.retryPending && r.retries >= 2 && r.recoveries == 0
                    && r.initResult == Kvasir::Clocks::InitResult::pllSysNotLocked,
                  "while the fault lasts the main loop's retries fail too (PLL_SYS did not lock)");
            auto const gap = longestGapUs.load(std::memory_order_relaxed);
            UC_LOG_I("longest gap between 1 ms timer interrupts during {} failed retries: {} us",
                     r.retries,
                     gap);
            judge(gap < 5'000,
                  "a retry waits for the PLL with interrupts on: no 1 ms timer interrupt held back "
                  "5 ms");
            repairBlocked.store(false, std::memory_order_relaxed);
            if(sabotaging.exchange(false, std::memory_order_relaxed)) { Saboteur::stop(sabotage); }
            UC_LOG_I("the fault is gone after {} failed retries: the next retry may repair",
                     r.retries);
        }

        auto const eventCount = lastEvent.load(std::memory_order_relaxed);
        if(eventCount != seen) {
            seen           = eventCount;
            auto const r   = Resus::report();
            auto const now = Fc::measureGuarded(Kvasir::Clocks::Source::clkSys);
            UC_LOG_I(
              "resus event #{}: handler found clk_sys at {} kHz, {} kHz after its repair "
              "({}, clock init: {}); clk_sys now {} kHz, status {}, clk_ref switch timeouts {}",
              r.events,
              r.khzBefore,
              r.khzAfter,
              r.repaired
                ? std::string_view{"flash back at full speed"}
                : std::string_view{"REPAIR FAILED, flash left slow, retried by the main loop"},
              Kvasir::Clocks::name(r.initResult),
              now.khz,
              Resus::resuscitated() ? std::string_view{"still flagged"}
                                    : std::string_view{"released"},
              r.selectTimeouts);
            if(r.events == blockEvent) {
                judge(!r.repaired && r.retryPending && r.failed == 1 && !atFullSpeed(now.khz)
                        && r.initResult == Kvasir::Clocks::InitResult::pllSysNotLocked,
                      "the repair under the fault fails: PLL_SYS did not lock, clk_sys stays on "
                      "clk_ref, a retry is due");
                // from here on only the retries run: the gap watch starts
                longestGapUs.store(0, std::memory_order_relaxed);
                gapWatch.store(true, std::memory_order_relaxed);
            } else {
                judge(r.repaired && !r.retryPending && atFullSpeed(now.khz),
                      "the handler repairs the clock");
            }
        }

        if(auto const r = Resus::report(); r.recoveries != recoveries) {
            recoveries   = r.recoveries;
            auto const f = Fc::measureGuarded(Kvasir::Clocks::Source::clkSys);
            UC_LOG_I(
              "repaired later by the main loop: retry {}, clk_sys {} kHz after it, {} kHz now",
              r.retries,
              r.khzAfter,
              f.khz);
            judge(r.repaired && !r.retryPending && atFullSpeed(f.khz)
                    && r.initResult == Kvasir::Clocks::InitResult::ok
                    && !repairBlocked.load(std::memory_order_relaxed),
                  "the main loop's retry repairs the clock once the fault has gone");
        }

        if(!done && seen == events) {
            done         = true;
            auto const r = Resus::report();
            judge(r.events == events && r.failed == 1 && r.recoveries == 1 && !r.retryPending,
                  "three events, one failed repair, recovered once, nothing pending");
            UC_LOG_I("RESUS|DONE|ok={}|fail={}", ok, fail);
        }

        Startup::run<Kvasir::Hook::MainLoop>();   // StackProtector, and Resus::turn() - the retry
    }
}

template struct Kvasir::Startup::Start<Startup>;
