// 81_panic_halt: the debugging side of Kvasir::Panic. The image opts into the halt: its
// Panic::PanicReaction is OnPanic::Halt (the default reboots), and its fault handler ends in the
// breakpoint loop (Fault::OnFault::Halt, not the default panic path). A panic records the cause and
// the site, then stops on a breakpoint with the debugger attached. Which fatal path runs is chosen from outside, by writing a number into `request`
// through the log printer; `kvasir_bench.py crash` then reads the record and names it.
//
// What it shows
//   - Kvasir::Panic::OnPanic::Halt, named through the Panic::PanicReaction hook: Panic::record() +
//     halt() on bkpt 5 (bkpt 6 for a fault or a
//     sanitizer report, bkpt 7 for an unhandled interrupt) - the core stops where the debugger can
//     see it, the record in .noInit says why
//   - the record's site: raise()'s caller, or for a library path (abort, exit, __stack_chk_fail,
//     operator new, a sanitizer handler) the library function's caller; and its detail (an
//     unhandled interrupt's exception number, exit()'s status)
//   - a code path set off on a running board without halting it: a volatile word the loop polls,
//     written through the printer's control socket (`kvasir_bench.py`, uc_log_client req_write)
//   - the boot report (Kvasir::Boot::Report<>, before main): after the next reset the log names the panic
//
// 80_panic_reboot is the product side: the same paths, a handler of its own that reboots; an image
// that names nothing reboots by default.
#include "Board.hpp"
#include "Periodic.hpp"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// the halt, by name: a panic stops on its breakpoint, a fault on bkpt 6 inside the fault handler
template<>
struct Kvasir::Panic::PanicReaction<Kvasir::Tag::User> {
    using type = Kvasir::Panic::OnPanic::Halt;
};

template<>
struct Kvasir::Fault::FaultReaction<Kvasir::Tag::User> {
    using type = Kvasir::Fault::OnFault::Halt;
};

using HaltingFaultHandler = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.cleanUp = false}>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         HaltingFaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
// Written from outside (the printer's control socket): 1 assert, 2 abort, 3 exit(7), 4 a smashed
// stack, 5 a division by zero, 6 new without a heap, 7 an unhandled interrupt, 8 KVASIR_PANIC.
// [[gnu::used]]: the symbol stays for the host to find, even though only the loop reads it.
[[gnu::used]] std::uint32_t volatile request{};

int volatile zero = 0;

[[gnu::noinline]] void smashStack() {
    char                 buffer[8];
    char volatile* const p = buffer;
    for(std::size_t i = 0; i != sizeof(buffer) + 64; ++i) { p[i] = 0x5A; }
}

void setOff(std::uint32_t r) {
    switch(r) {
    case 1: assert(zero != 0 && "requested over the probe"); break;
    case 2: std::abort();
    case 3: std::exit(7);
    case 4: smashStack(); break;
    case 5:
        {
            [[maybe_unused]] int const q = 1000 / zero;
            UC_LOG_W("1000 / 0 = {} without a panic: this core divides by zero without a trap", q);
            break;
        }
    case 6:
        {
            void const* const p = ::operator new(16);   // explicit: a new-expression may be elided
            UC_LOG_W("operator new returned {}", reinterpret_cast<std::uintptr_t>(p));
            break;
        }
    case 7:
        apply(Kvasir::Nvic::makeEnable(Kvasir::Interrupt::i2c1),
              Kvasir::Nvic::makeSetPending(Kvasir::Interrupt::i2c1));
        break;
    case 8:  KVASIR_PANIC("requested over the probe: {}", r); break;
    default: UC_LOG_W("request {}: nothing to set off", r); break;
    }
}
}   // namespace

int main() {
    HW::logBoardBanner();
    // version, reset cause, and the fault or panic the run before this one ended in
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I(
      "81_panic_halt: write 1..8 into `request` to set off a panic (1 assert, 2 abort, "
      "3 exit, 4 stack smash, 5 division by zero, 6 new, 7 interrupt, 8 KVASIR_PANIC)");

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        if(auto const r = request; r != 0) {
            request = 0;
            UC_LOG_I("PANIC|REQUEST|{}", r);
            setOff(r);
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
