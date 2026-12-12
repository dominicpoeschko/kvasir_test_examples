// 68_aon_alarm: a wall-clock alarm. On the RP2350 the always-on timer's alarm, armed
// 1500 ms ahead, firing in the powman_timer interrupt; on the RP2040 the RTC's alarm, a
// calendar match, armed 2 s ahead (the RTC counts whole seconds), firing in the rtc
// interrupt. Either handler re-arms from the previous deadline, so the period has no
// drift; the loop reports every alarm with how late the interrupt ran. pico-examples'
// rtc/rtc_alarm and rtc_alarm_repeat.
//
// What it shows
//   - Kvasir::Powman::Alarm<AonTimer, &callback> (chip/rp_common/Powman.hpp): the one
//     comparator of the always-on timer as a Startup-list peripheral with its interrupt;
//     armAt() / armIn() / disarm() / armed()
//   - on the RP2040, Kvasir::Rtc::Alarm<Rtc, &callback> (chip/rp_common/Rtc.hpp): the
//     IRQ_SETUP match on year..second, disabled before the callback because the interrupt
//     stays asserted for the whole matching second
//   - a periodic alarm re-armed from the handler at the last deadline plus the period; a
//     handler that ran a period or more late (interrupts masked for a flash erase, say)
//     skips the deadlines it missed instead of firing them back to back, and says so
//   - "write the deadline, then arm" as one function with a signal fence between: the
//     handler reads the deadline the comparator was armed with, never a newer one
//   - ISR to loop through 32-bit atomics only: the alarm count, the lateness and the
//     skipped periods cross, the 64-bit deadline does not - the loop derives it from the
//     counts and the first deadline (a plain 64-bit read of the ISR's variable could tear)
//   - the alarm as a wake-up: PowerUp = true makes the same POWMAN alarm bring the chip
//     out of the low-power states (not entered here; the flag is what a sleep would use)
#include "Board.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>

// The chip-specific header is the one thing that has to stay an #if: the block behind it
// exists on one chip only. The chip package's own header name is the test.
#ifdef KVASIR_CHIP_RP2040
    #include <chip/rp_common/Rtc.hpp>
#else
    #include <chip/rp_common/Powman.hpp>
#endif
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

void onAlarm();

namespace {
// The two blocks behind one face: a Stamp is the wall clock's own unit (milliseconds on
// the POWMAN timer, seconds on the RTC), `wallNow()` reads it and `armHardware()` loads
// the comparator.
#ifdef KVASIR_CHIP_RP2040
using WallClock = Kvasir::Rtc::Rtc<HW::crystalSpeed>;
using Alarm     = Kvasir::Rtc::Alarm<WallClock, &onAlarm>;
using Stamp     = std::chrono::seconds;

constexpr auto period = 2s;

Stamp wallNow() { return Stamp{WallClock::now().toUnixSeconds()}; }

void armHardware(Stamp when) { Alarm::armAt(Kvasir::Rtc::DateTime::fromUnixSeconds(when.count())); }
#else
using WallClock = Kvasir::Powman::AonTimer<HW::crystalSpeed>;
using Alarm     = Kvasir::Powman::Alarm<WallClock, &onAlarm>;
using Stamp     = std::chrono::milliseconds;

constexpr auto period = 1500ms;

Stamp wallNow() { return WallClock::now(); }

void armHardware(Stamp when) { Alarm::armAt(when); }
#endif
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         WallClock,
                                         Alarm>;

namespace {
// Lateness travels through a 32-bit atomic as the Stamp's own rep and is a Stamp again on
// the other side, so nothing has to say out loud which unit this board's clock counts in.
using Late = std::chrono::duration<std::int32_t, Stamp::period>;

std::atomic<std::uint32_t> alarms{0};
std::atomic<Late::rep>     late{0};
std::atomic<std::uint32_t> skipped{0};   // periods the handler skipped, in total

// The ISR's deadline. Written by main() once before the alarm is first armed, then by the
// handler only: a Stamp is 64 bits wide and a read from the loop while the handler adds
// the period could tear, so the loop never reads it - it computes the same value from the
// alarm count instead.
Stamp due{};

// The invariant: `due` is the deadline the comparator is armed with, always. The store
// comes first and the fence keeps the compiler from sinking it past the register write, so
// when the interrupt fires the handler finds the deadline it fired for. The handler runs on
// this core, so a compiler fence is what the ordering needs, not a hardware barrier.
void arm(Stamp when) {
    due = when;
    std::atomic_signal_fence(std::memory_order_release);
    armHardware(when);
}
}   // namespace

void onAlarm() {
    auto const now    = wallNow();
    auto const behind = now - due;
    late.store(std::chrono::duration_cast<Late>(behind).count(), std::memory_order_relaxed);
    apply(toggle(HW::Pin::led{}));
    // From the deadline, not from now, so there is no drift. A handler that ran late by a
    // period or more has missed deadlines: those are skipped (the next one is the first
    // still ahead of now), not fired back to back; `late` is the signal, `skipped` the
    // count.
    std::uint32_t missed = 0;
    if(behind >= period) {
        missed = static_cast<std::uint32_t>(behind / period);
        skipped.fetch_add(missed, std::memory_order_relaxed);
    }
    arm(due + (missed + 1) * period);
    alarms.fetch_add(1, std::memory_order_release);   // publishes `late` and `skipped` with it
}

int main() {
    HW::logBoardBanner();
    UC_LOG_I("68_aon_alarm: wall-clock alarm every {}, re-armed from the handler", period);

#ifdef KVASIR_CHIP_RP2040
    // The RTC does not run until it is set; the alarm is a calendar match, so it needs a
    // calendar to match against. The epoch is as good as any.
    if(!WallClock::set({})) { UC_LOG_W("68_aon_alarm: the RTC did not take the time"); }
#endif

    // After alarm n the handler has armed firstDue + (n + skipped) * Period; the loop
    // reconstructs that from the two counts rather than reading `due` under the
    // handler's feet.
    Stamp const firstDue = wallNow() + period;
    arm(firstDue);

    std::uint32_t seen        = 0;
    std::uint32_t seenSkipped = 0;
    while(true) {
        auto const n = alarms.load(std::memory_order_acquire);
        if(n != seen) {
            seen                  = n;
            auto const skippedNow = skipped.load(std::memory_order_relaxed);
            if(skippedNow != seenSkipped) {
                UC_LOG_W("alarm #{}: {} periods skipped ({} in total)",
                         n,
                         skippedNow - seenSkipped,
                         skippedNow);
                seenSkipped = skippedNow;
            }
            UC_LOG_I("alarm #{} at {}, {} late, next at {} (armed {})",
                     n,
                     wallNow(),
                     Late{late.load(std::memory_order_relaxed)},
                     firstDue + (n + skippedNow) * period,
                     Alarm::armed());
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
