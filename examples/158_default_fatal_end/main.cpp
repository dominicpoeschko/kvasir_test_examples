// 158_default_fatal_end: an image that names no panic handler and keeps the board's Fault::HandlerFor<> recovers from a
// panic and from a fault by itself: each records what happened, then the chip reboots - with a debugger attached or
// not, with a log printer listening or not. A tour across those reboots: boot 1 sets off a KVASIR_PANIC, boot 2 an
// undefined instruction (a fault), boot 3 checks both records and keeps saying the tally.
//
// What it shows
//   - Kvasir::Panic's default handler (Runtime/Panic.hpp): record, uc_log::drain(), the chip's reboot through its late
//     port hook Port::Reboot<Tag::User> (chip_rp_common Reboot.hpp: the boot ROM's reboot, announced to the printer)
//   - Fault::HandlerFor<>'s default reaction, Fault::OnFault::Panic: a fault ends where a panic ends - the fault
//     record, and a panic record "fault" whose detail is the exception number (3 = HardFault on the M0+, 6 =
//     UsageFault on the M33 for an undefined instruction)
//   - what the default does not look at: whether halting debug is on (the image's own Panic::FatalStartReaction notes
//     Core::haltingDebug() at each fatal start, `unknown` on the M0+); an image that wants the halt names
//     Panic::OnPanic::Halt (81_panic_halt)
//   - the bounded wait (3 s) before a fatal reset for a printer that heard the last one and is still reconnecting
//   - Kvasir::Boot::logBoot(): the next boot names the panic and the fault
//
// Each step waits 5 s after its boot before it sets off its path: time to stop the printer for the unheard run
// (README "Running it").
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
// The tour, kept in .noInit across the reboots; volatile: written on a fatal path, read back after it.
struct Tour {
    static constexpr std::uint32_t magicValue = 0xDEFA'0E9DU;
    static constexpr std::uint32_t expectValue
      = 0xE7EC'7ED2U;   // a fatal path of ours is under way
    std::uint32_t magic;
    std::uint32_t expect;
    std::uint32_t next;          // 0 the panic, 1 the fault, 2 done
    std::uint32_t reboots;       // fatal ends that came back as a reboot
    std::uint32_t panicSeen;     // the boot after step 0 found the panic record
    std::uint32_t faultSeen;     // the boot after step 1 found a panic "fault" record
    std::uint32_t faultDetail;   // its detail: the exception number
    std::uint32_t
      debugAtFatal;   // Core::haltingDebug() at the last fatal start: 0 off, 1 on, 2 unknown
    std::uint32_t printerHeard;   // a printer listened when the last step set off its path
};

[[gnu::section(".noInit")]] Tour volatile tour;
}   // namespace

// The image's fatal start (it runs at beginFatal and in the dispatch): the LED off, and whether halting debug was on.
struct NoteDebugger {
    static void operator()() {
        apply(clear(HW::Pin::led{}));
        tour.debugAtFatal = static_cast<std::uint32_t>(Kvasir::Core::haltingDebug());
    }
};

template<>
struct Kvasir::Panic::FatalStartReaction<Kvasir::Tag::User> {
    using type = NoteDebugger;
};

namespace {
using Cause = Kvasir::Panic::Cause;

constexpr std::array<std::string_view, 3> debugNames{"off", "on", "unknown"};

std::string_view debugName(std::uint32_t d) { return d < debugNames.size() ? debugNames[d] : "?"; }

void sayTally() {
    UC_LOG_I(
      "DEFAULT-END|DONE|reboots={}|panic={}|fault={}|fault detail={}|halting debug at the last "
      "fatal start={}"
      "|printer heard the last={}",
      tour.reboots,
      tour.panicSeen,
      tour.faultSeen,
      tour.faultDetail,
      debugName(tour.debugAtFatal),
      tour.printerHeard);
}
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause = Kvasir::PM::resetCause();
    auto const last  = Kvasir::Panic::lastPanic.load();   // a Panic::FullRecord
    // the boot report: version, reset cause, the fault frame and "the run before this one ended in a panic: ..."
    Kvasir::Boot::logBoot(cause);

    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    if(!tourBoot) {
        UC_LOG_I("158_default_fatal_end: reset cause {}: the tour starts", cause);
        tour.magic        = Tour::magicValue;
        tour.next         = 0;
        tour.reboots      = 0;
        tour.panicSeen    = 0;
        tour.faultSeen    = 0;
        tour.faultDetail  = 0;
        tour.debugAtFatal = 0xFF;
        tour.printerHeard = 0;
    } else {
        tour.reboots   = tour.reboots + 1;
        auto const got = last ? static_cast<Cause>(last->cause) : Cause::assertion;
        if(tour.next == 1) {
            tour.panicSeen = last && got == Cause::user ? 1U : 0U;
        } else if(tour.next == 2) {
            tour.faultSeen   = last && got == Cause::fault ? 1U : 0U;
            tour.faultDetail = last ? last->detail : 0U;
        }
        UC_LOG_I(
          "DEFAULT-END|BOOT|after step {}|record {}|detail {}|halting debug at the fatal start {}",
          tour.next - 1,
          std::string_view{last ? Kvasir::Panic::name(got) : "none"},
          last ? last->detail : 0U,
          debugName(tour.debugAtFatal));
    }

    if(tour.next < 2) {
        auto const k = tour.next;
        UC_LOG_I("DEFAULT-END|STEP|{}|{} in 5 s",
                 k,
                 std::string_view{k == 0 ? "KVASIR_PANIC" : "udf (a fault)"});
        auto const until = Clock::now() + 5s;
        while(Clock::now() < until) {}
        tour.next         = k + 1;
        tour.printerHeard = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
        tour.expect       = Tour::expectValue;
        if(k == 0) {
            KVASIR_PANIC("158 step 0: on purpose");
        } else {
            asm volatile("udf #0" ::: "memory");
        }
        tour.expect = 0;
        UC_LOG_E("DEFAULT-END|STEP|{}|did not end the run|FAIL", k);
    }

    HW::Every<Clock> say{2s};
    HW::Every<Clock> blink{500ms};
    while(true) {
        if(say.due()) { sayTally(); }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
