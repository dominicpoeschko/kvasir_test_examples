// 149_crash_record_format: a crash-record format of the application's own (Kvasir::CrashRecord::Format, the
// extension point in kvasir/Runtime/CrashRecord.hpp). The format keeps the default panic record and adds what the
// application wants besides - here a count of every panic since the tour started, in a CRC-checked .noInit
// record of its own. A tour across boots: each boot checks what the panic of the boot before left behind, through
// the SDK's own readers (Boot::takePrevious, logBoot), then sets off the next panic. The last boot prints the tally.
//
// What it shows
//   - a format is a struct with its options, a Panic part and a Fault part; the hook RecordFormat = it, before
//     anything instantiates the panic path - one line, as for Full<{...}>
//   - the Panic part's four operations (CrashRecord::PanicPart: recorded, cause, record, take): here inherited from
//     Full's and one replaced - record() counts, then records as Full does
//   - the Fault part and the options reused from Full<> (using Fault = Full<>::Fault): the fault handler, the boot
//     guard and the boot report call the format and never ask which one it is
//   - a format that is not one (no take(), say) is a compile error naming CrashRecord::PanicPart
#include <cstdint>
#include <kvasir/Runtime/CrashRecord.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Persistent.hpp>
#include <kvasir/Util/attributes.hpp>

namespace Example {
struct PanicsTag {
    static constexpr std::uint32_t id = Kvasir::persistentId("XPAN");
};

// every panic since the tour started: the format's own record, written from the panic handler (word stores and the
// CRC, no lock, no log - Persistent.hpp)
[[gnu::used, KVASIR_NOINIT]] inline Kvasir::Persistent<std::uint32_t, PanicsTag> panicsInAll;
}   // namespace Example

struct CountingFormat {
    using Default = Kvasir::CrashRecord::Full<>;

    static constexpr Kvasir::CrashRecord::Options options
      = Default::options;   // what the fault handler records

    struct Panic : Default::Panic {   // recorded(), cause(), take(): Full's

        static void record(Kvasir::Panic::Info const& info) {
            Example::panicsInAll.update([](std::uint32_t& n) { n = n + 1; });
            Default::Panic::record(info);
        }
    };

    using Fault = Default::Fault;
};

static_assert(Kvasir::CrashRecord::Format<CountingFormat>);
static_assert(Kvasir::CrashRecord::PanicPart<CountingFormat::Panic>);

// The format goes before anything instantiates the panic path or the fault handler (Board.hpp below).
template<>
struct Kvasir::CrashRecord::RecordFormat<Kvasir::Tag::User> {
    using type = CountingFormat;
};

#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// The application's end of the line: keep the reason (through the format), then restart the chip.
struct RebootOnPanic {
    [[noreturn]] static void operator()(Kvasir::Panic::Info const& info) {
        Kvasir::Panic::record(info);
        Kvasir::Bootrom::reboot();
    }
};

template<>
struct Kvasir::Panic::PanicReaction<Kvasir::Tag::User> {
    using type = RebootOnPanic;
};

using Startup = Kvasir::Startup::
  Startup<HW::ClockSettings, Clock, HW::ComBackend, Kvasir::Boot::ReportInMain, HW::LedPinConfig>;

namespace {
constexpr std::uint32_t steps = 3;

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xF0A7'7E11U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED1U;   // a panic of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  printerWasListening;
    std::uint32_t                  next;   // the step the next boot sets off
    std::uint32_t                  ok;
    std::uint32_t                  failed;
};

// volatile: uninitialised and read back after a reset (LTO would narrow it otherwise)
[[gnu::section(".noInit")]] Tour volatile tour;
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause    = Kvasir::PM::resetCause();
    auto const previous = Kvasir::Boot::takePrevious();   // the panic, through the format's take()
    Kvasir::Boot::logBoot(cause, previous);

    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.next != 0
                       && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    if(tourBoot && tour.printerWasListening == 1U) {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    }
    if(!tourBoot) {
        UC_LOG_I("149_crash_record_format: reset cause {}: the tour starts ({} panics)",
                 cause,
                 steps);
        tour.magic               = Tour::magicValue;
        tour.next                = 0;
        tour.ok                  = 0;
        tour.failed              = 0;
        tour.printerWasListening = 0;
        Example::panicsInAll.clear();
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    } else {
        // the panic of the boot before: Full's record (one, KVASIR_PANIC) and the format's own count
        auto const inAll = Example::panicsInAll.load().value_or(0);
        bool const ok
          = previous.panic && previous.panic->count == 1
         && static_cast<Kvasir::Panic::Cause>(previous.panic->cause) == Kvasir::Panic::Cause::user
         && inAll == tour.next && !CountingFormat::Panic::recorded();   // takePrevious() took it
        if(ok) {
            tour.ok = tour.ok + 1;
        } else {
            tour.failed = tour.failed + 1;
        }
        UC_LOG_I("FORMAT|CHECK|{}|panic recorded {}|panics in all {}|{}",
                 tour.next - 1,
                 previous.panic.has_value(),
                 inAll,
                 std::string_view{ok ? "ok" : "FAIL"});
    }

    if(tour.next < steps) {
        auto const k = tour.next;
        tour.next    = k + 1;   // before the panic: the next boot checks step k
        UC_LOG_I("FORMAT|STEP|{}|KVASIR_PANIC", k);
        auto const until = Clock::now() + 50ms;
        while(Clock::now() < until) {}
        tour.expect              = Tour::expectValue;
        tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
        KVASIR_PANIC("tour step {}: on purpose", k);
    }

    UC_LOG_I("FORMAT|DONE|ok={}|failed={}", tour.ok, tour.failed);
    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
