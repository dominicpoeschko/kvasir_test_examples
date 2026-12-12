// 135_libc_exit_record: an assertion inside llvm-libc ends in a panic record that names the site. The first boot frees
// a pointer the heap never handed out; llvm-libc's freelist heap checks it (LIBC_ASSERT), writes the assert's text
// and calls internal::exit(0xFF) -> __llvm_libc_exit (Kvasir_SDK StartUp.hpp) -> Panic::raiseAt. The handler records
// and reboots, the next boot judges the record. llvm-libc trees only (registered with CLIB llvm, HEAP_SIZE 1k).
//
// What it shows
//   - __llvm_libc_exit: beginFatal, the "libc exit(255)" line, a panic with cause abort and the exit status (255) as
//     its detail
//   - the record's site is the asserting code, not __llvm_libc_exit or internal::exit (inline since Kvasir's patch of
//     llvm-libc's OSUtil/exit.h): `kvasir_bench.py crash` symbolises the PC to the heap's free
//   - the libc's own assert text before it ("libc: ...freelist_heap.h:...: Assertion failed: ...")
//   - the boot report (Kvasir::Boot::logBoot) on every boot
// Judges itself: LIBCEXIT|DONE|ok=..|failed=..
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// keep the record for the next boot, then restart the chip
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

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
// the step under way, kept in .noInit across the reboot it causes
struct State {
    static constexpr std::uint32_t expectValue = 0x11BC'E417U;
    std::uint32_t                  expect;
};

[[gnu::section(".noInit")]] State volatile state;

// not from the heap: a static, through a volatile pointer so neither compiler sees the free() of a non-heap object
int notFromTheHeap     = 0;
void* volatile foreign = &notFromTheHeap;
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause  = Kvasir::PM::resetCause();
    auto const record = Kvasir::Panic::lastPanic.load();
    auto const last   = record ? std::optional<std::uint32_t>{record->cause} : std::nullopt;
    auto const detail = record ? record->detail : 0U;
    auto const pc     = record ? record->pc : 0U;
    Kvasir::Boot::logBoot(cause);

    bool const judged = (cause == Kvasir::PM::ResetCause::watchdogForce
                         || cause == Kvasir::PM::ResetCause::watchdogTimer)
                     && state.expect == State::expectValue;
    state.expect      = 0;
    if(judged) {
        bool const ok = last && *last == static_cast<std::uint32_t>(Kvasir::Panic::Cause::abort)
                     && detail == 255U && pc != 0U;
        UC_LOG_I("LIBCEXIT|CHECK|free() of a foreign pointer|{}|PC={:#010x}|detail={}|{}",
                 std::string_view{
                   last ? Kvasir::Panic::name(static_cast<Kvasir::Panic::Cause>(*last)) : "none"},
                 pc,
                 detail,
                 std::string_view{ok ? "ok" : "FAIL"});
        UC_LOG_I("LIBCEXIT|DONE|ok={}|failed={}", ok ? 1 : 0, ok ? 0 : 1);
    } else {
        // a printer's flash or reset may still be reconnecting: the reboot must not fall into that
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
        UC_LOG_I(
          "LIBCEXIT|STEP|free() of a pointer the heap never handed out|expecting abort, detail "
          "255");
        auto const until = Clock::now() + 50ms;   // the line has to leave before the panic reboots
        while(Clock::now() < until) {}
        state.expect = State::expectValue;
        // NOLINTNEXTLINE(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory) // the bad free() is the test
        std::free(foreign);
        state.expect = 0;
        UC_LOG_E("LIBCEXIT|CHECK|free() of a foreign pointer|did not panic|FAIL");
        UC_LOG_I("LIBCEXIT|DONE|ok=0|failed=1");
    }

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
