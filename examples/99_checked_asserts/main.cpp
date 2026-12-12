// 99_checked_asserts: KVASIR_CHECK, KVASIR_SOFT_CHECK and their levels (kvasir/Runtime/Check.hpp). A number
// written into `request` through the log printer trips one check; a check that fails logs its operands, then
// panics (this image names Panic::OnPanic::Halt: record and halt on a breakpoint; `kvasir_bench.py crash` names
// the site).
//
// What it shows
//   - KVASIR_CHECK_LE(a, b, "fmt", args...): the expression's text is part of the cataloged format string,
//     only the two values (and the user's arguments) travel: "CHECK(used <= room) failed: 96 vs 64: fifo 2
//     overflow"; an enum is logged by name, a bit-field operand binds, -1 vs 0xFFFFFFFFu is a failure (the
//     values compare, not the bits)
//   - Kvasir::Panic::Cause::checkFailed as the panic's cause
//   - KVASIR_SOFT_CHECK: an expression; a failure logs an error and returns false - then the policy: a panic
//     in the sanitize variant (KVASIR_SOFT_CHECK_ESCALATE), carry on elsewhere
//   - KVASIR_CHECK_UNREACHABLE and the debug checks: KVASIR_DCHECK is compiled out in release_log and release
//     (KVASIR_DCHECK_LEVEL 0 there, kvasir_executable_variants' default)
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/Check.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// the halt, by name (the default end reboots): a panic stops on its breakpoint for `kvasir_bench.py crash`
template<>
struct Kvasir::Panic::PanicReaction<Kvasir::Tag::User> {
    using type = Kvasir::Panic::OnPanic::Halt;
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace Example {
enum class Mode : std::uint8_t { idle, run, invalid };

// written over the probe (README "Running it"); volatile: the compiler must read it every turn
[[gnu::used]] inline std::uint32_t volatile request = 0;

struct Bits {
    unsigned slot : 3;
};

// not constants to the compiler, so every check is decided at run time
inline std::uint32_t volatile used = 96;
inline std::uint32_t volatile room = 64;
inline int volatile minusOne       = -1;

namespace {
    [[gnu::noinline]] void trip(std::uint32_t r,
                                Bits          b,
                                Mode          m) {
        std::uint32_t const u = used;
        std::uint32_t const f = room;
        switch(r) {
        case 1: KVASIR_CHECK_LE(u, f, "fifo {} overflow", 2); break;
        case 2: KVASIR_CHECK_NE(m, Mode::invalid); break;
        case 3: KVASIR_CHECK_LT(b.slot, 4U); break;
        case 4: KVASIR_CHECK_EQ(minusOne, 0xFFFF'FFFFU); break;
        case 5:
            if(!KVASIR_SOFT_CHECK(u <= f, "dropping {} bytes", u - f)) {
                UC_LOG_I("request 5: the soft check failed, recovered");
            }
            break;
        case 6: KVASIR_CHECK_UNREACHABLE("request {}", r); break;
        case 7:
            KVASIR_DCHECK_LE(u, f);
            UC_LOG_I("request 7: KVASIR_DCHECK is compiled out in this variant (DCHECK level {})",
                     KVASIR_DCHECK_LEVEL);
            break;
        case 8:
            {
                // libc++'s own check, in the sanitize variant (debug hardening): its message in the log
                std::array<std::uint32_t, 4> a{};
                UC_LOG_I("request 8: a[{}] = {}", r, a[r]);
                break;
            }
        default: UC_LOG_W("request {}: nothing behind it (1..8)", r); break;
        }
    }
}   // namespace
}   // namespace Example

int main() {
    HW::logBoardBanner();
    // the version, the reset cause, and "the run before this one ended in a panic: check failed, PC=..."
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I(
      "99_checked_asserts: CHECK level {}, DCHECK level {}, soft checks {}; write 1..8 into "
      "Example::request",
      KVASIR_CHECK_LEVEL,
      KVASIR_DCHECK_LEVEL,
      std::string_view{KVASIR_SOFT_CHECK_ESCALATE != 0 ? "escalate" : "continue"});

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(auto const r = Example::request; r != 0) {
            Example::request = 0;
            Example::trip(r, Example::Bits{.slot = 6}, Example::Mode::invalid);
        }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
