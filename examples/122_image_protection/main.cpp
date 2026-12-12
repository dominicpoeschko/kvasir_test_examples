// 122_image_protection: the guards a firmware can run beside its own work, all from the Startup
// list - the MPU over the image's layout, the FPU's exception flags and the stack's high-water
// mark - with a request word that `kvasir_bench.py poke` writes to set each one off. Judges
// itself: IMGPROT|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Mpu::ImageProtection (chip/Mpu.hpp): the code read-only, everything writable never
//     executed, the regions from the linker scripts' symbols (Mpu::imageLayout(), logged), on
//     only while no debugger has halting debug on (DHCSR.C_DEBUGEN) and following the bit every
//     turn. status() for the log
//   - Kvasir::Fpu::ExceptionMonitor (core/Fpu.hpp): FPSCR's invalid / divide-by-zero / overflow
//     flags taken once a turn - sqrt(-1), x / 0, a product past FLT_MAX; and that a NaN compared
//     with < raises invalid under gcc (vcmpe) but not under clang (vcmp)
//   - Kvasir::StackHighWater<> (kvasir/Runtime/StackUsage.hpp): StackUsage's paint, counted again a
//     slice per turn, so free() is at hand without StackUsage::free()'s whole scan
//   - `kvasir_bench.py poke` (Kvasir_SDK tools): writes the request word while the core runs
//   - the MPU's catch, without a probe: with C_DEBUGEN clear for a second the flash image sets
//     off a call into .bss and a write into the code, one per boot (the fault handler reboots),
//     and checks the next boot's fault record: IACCVIOL, then DACCVIOL with MMFAR at the
//     target (the write through Kvasir::Fault::Inject::writeToCode, kvasir/Runtime/FaultInject.hpp). A RAM image
//     skips it: the reboot starts the flash instead
#include <kvasir/Runtime/CrashRecord.hpp>
#include <kvasir/StartUp/StartUp.hpp>

// The full record (CFSR, MMFAR) for the MPU's faults; before anything instantiates the handler.
template<>
struct Kvasir::CrashRecord::RecordFormat<Kvasir::Tag::User> {
    using type = Kvasir::CrashRecord::Full<{.stackBytes = 64}>;
};

#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/Mpu.hpp>
#include <chrono>
#include <core/Barrier.hpp>
#include <core/Fpu.hpp>
#include <cortex_common/Debug.hpp>
#include <cstddef>
#include <cstdint>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/Runtime/FaultInject.hpp>
#include <kvasir/Runtime/StackUsage.hpp>
#include <limits>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

// The fault's last act: reboot, so the next boot reads the record (96_fault_records).
struct RebootAction {
    [[noreturn]] void operator()() { Kvasir::Bootrom::reboot(); }
};

// every fault handler of the image ends in it (the hook FaultReaction); no clean-up besides the record
template<>
struct Kvasir::Fault::FaultReaction<Kvasir::Tag::User> {
    using type = RebootAction;
};

using RebootingFaultHandler = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.cleanUp = false}>;

using Protection = Kvasir::Mpu::ImageProtection;
using FpuMonitor = Kvasir::Fpu::ExceptionMonitor;
using Stack      = Kvasir::StackHighWater<>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::ReportInMain,
                                         RebootingFaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Protection,
                                         FpuMonitor,
                                         Stack>;

namespace {
#ifdef KVASIR_RAM_ONLY
constexpr bool ramImage = true;
#else
constexpr bool ramImage = false;
#endif

// How long C_DEBUGEN must read clear before the board counts as running on its own: the log
// printer's start leaves it clear for up to ~90 ms (ImageCheck.hpp CoreDebug).
constexpr auto standalone = 1s;
constexpr auto status     = 2s;

// The request word: `kvasir_bench.py poke <tree> 122_image_protection_sanitize strayRequest N`.
enum class Request : std::uint32_t {
    none        = 0,
    invalid     = 1,   // sqrt(-1)
    divByZero   = 2,   // 1 / 0
    overflow    = 3,   // FLT_MAX * 2
    executeData = 4,   // a call into .bss: returns while the MPU is off, IACCVIOL while on
    writeCode   = 5,   // a write into .text: only while the MPU is on (off, into the XIP cache)
    nanCompare  = 6,   // a quiet NaN compared with <: invalid under gcc only
};

std::uint32_t volatile strayRequest;

// Run-time operands: nothing here may fold at compile time.
float volatile zero  = 0.0F;
float volatile quiet = std::numeric_limits<float>::quiet_NaN();
float volatile sink;
std::uint32_t volatile codeInData;   // .bss: never executed under the MPU

// CFSR's MemManage bits: IACCVIOL 0, DACCVIOL 1, MMFARVALID 7 (Armv8-M ARM DDI0553B.y D1.2.167).
constexpr std::uint32_t iaccviol   = 1U << 0U;
constexpr std::uint32_t daccviol   = 1U << 1U;
constexpr std::uint32_t mmfarvalid = 1U << 7U;

// A word of the code to write to: the start of a function that stays in the image.
[[gnu::noinline]] std::uint32_t codeTarget() {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&codeTarget)) & ~1U;
}

void setOff(Request r) {
    switch(r) {
    case Request::none: break;
    case Request::invalid:
        {
            float const minusOne = zero - 1.0F;
            asm volatile("vsqrt.f32 %0, %1" : "=t"(sink) : "t"(minusOne));
            break;
        }
    case Request::nanCompare: sink = quiet < 1.0F ? 1.0F : 0.0F; break;
    case Request::divByZero:
        {
            // in asm: clang's sanitize variant counts a float division by zero as UB
            float const one = 1.0F + zero;
            float const z   = zero;
            asm volatile("vdiv.f32 %0, %1, %2" : "=t"(sink) : "t"(one), "t"(z));
            break;
        }
    case Request::overflow: sink = std::numeric_limits<float>::max() * (2.0F + zero); break;
    case Request::executeData:
        codeInData = 0x4770'4770U;   // bx lr; bx lr
        Kvasir::Core::dsb();
        Kvasir::Core::isb();
        // blx in asm: -fsanitize=function would read a signature in front of a C++ call's target
        asm volatile("blx %0"
                     :
                     : "r"(reinterpret_cast<std::uintptr_t>(&codeInData) | 1U)
                     : "r0", "r1", "r2", "r3", "r12", "lr", "cc", "memory");
        break;
    case Request::writeCode: Kvasir::Fault::Inject::writeToCode(codeTarget()); break;
    }
}

int okCount   = 0;
int failCount = 0;

void check(bool             good,
           std::string_view what) {
    if(good) {
        ++okCount;
    } else {
        ++failCount;
    }
    UC_LOG_I("IMGPROT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// One main-loop turn: what the guards do between two requests.
void turn() { Startup::run<Kvasir::Hook::MainLoop>(); }

// One request, one turn, and FpuMonitor's counts must move by exactly the flag it raises.
void checkFpu(Request          r,
              std::string_view what) {
    turn();   // whatever was raised before is counted first
    auto const before = FpuMonitor::counts();
    setOff(r);
    turn();
    auto const after = FpuMonitor::counts();
    auto const d     = Kvasir::Fpu::Exceptions{.invalid   = after.invalid - before.invalid,
                                               .divByZero = after.divByZero - before.divByZero,
                                               .overflow  = after.overflow - before.overflow};
    // gcc compares with vcmpe (raises invalid on a quiet NaN), clang 23 with vcmp (does not)
#ifdef __clang__
    constexpr std::uint32_t compareRaises = 0;
#else
    constexpr std::uint32_t compareRaises = 1;
#endif
    bool const good
      = (r == Request::invalid && d.invalid == 1 && d.divByZero == 0 && d.overflow == 0)
     || (r == Request::nanCompare && d.invalid == compareRaises && d.divByZero == 0
         && d.overflow == 0)
     || (r == Request::divByZero && d.invalid == 0 && d.divByZero == 1 && d.overflow == 0)
     || (r == Request::overflow && d.invalid == 0 && d.divByZero == 0 && d.overflow == 1);
    UC_LOG_I("IMGPROT|FPU|{}|invalid +{} divByZero +{} overflow +{}",
             what,
             d.invalid,
             d.divByZero,
             d.overflow);
    check(good, what);
}

// Two finished passes after the start: one that may have begun before the request.
template<typename Deadline>
bool twoPasses(Deadline until) {
    auto const first = Stack::passes();
    while(Stack::passes() < first + 2) {
        if(Clock::now() > until) { return false; }
        turn();
    }
    return true;
}

// Deeper than anything before it: the boot path alone has used a few KiB.
constexpr std::size_t deepBytes = 16 * 1024;

[[gnu::noinline]] std::uint32_t deepCall() {
    std::uint32_t volatile local[deepBytes / 4];
    for(std::uint32_t i = 0; i < deepBytes / 4; ++i) { local[i] = i; }
    return local[(deepBytes / 4) - 1];
}

// The fault tour (flash image, no debugger): one step per boot, kept in .noInit.
struct Tour {
    static constexpr std::uint32_t magicValue  = 0x1A6E'9707U;
    static constexpr std::uint32_t expectValue = 0xFA17'0122U;   // a fault of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  next;   // 1: executeData set off, 2: writeCode set off
    std::uint32_t                  ok;
    std::uint32_t                  failed;
};

[[gnu::section(".noInit")]] Tour volatile tour;

bool checkTourStep(Kvasir::Boot::Previous const& previous) {
    if(!previous.fault) {
        UC_LOG_E("IMGPROT|TOUR|step {} left no fault record|FAIL", tour.next);
        return false;
    }
    auto const& f    = *previous.fault;
    bool const  exec = tour.next == 1;
    auto const  want = exec ? iaccviol : (daccviol | mmfarvalid);
    bool const  good = (f.cfsr & want) == want && (exec || f.mmfar == codeTarget());
    UC_LOG_I("IMGPROT|TOUR|{}|cfsr={:#010x}|mmfar={:#010x}|pc={:#010x}|{}",
             std::string_view{exec ? "call into .bss" : "write into .text"},
             f.cfsr,
             f.mmfar,
             f.pc,
             std::string_view{good ? "ok" : "FAIL"});
    return good;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    auto const cause    = Kvasir::PM::resetCause();
    auto const previous = Kvasir::Boot::takePrevious();
    Kvasir::Boot::logBoot(cause, previous);

    // a tour boot: the watchdog reboot after a fault of ours (96_fault_records' rule)
    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    if(tourBoot) {
        if(checkTourStep(previous)) {
            tour.ok = tour.ok + 1;
        } else {
            tour.failed = tour.failed + 1;
        }
    } else {
        tour.magic  = Tour::magicValue;
        tour.next   = 0;
        tour.ok     = 0;
        tour.failed = 0;
    }

    auto const s = Protection::status();
    UC_LOG_I(
      "122_image_protection: {} image, MPU {}, debugger {}, {} regions programmed, {} refused",
      std::string_view{ramImage ? "RAM" : "flash"},
      std::string_view{s.enabled ? "on" : "off"},
      std::string_view{s.debuggerAttached ? "attached" : "not attached"},
      s.regions,
      s.invalid);
    std::uint8_t wanted = 0;
    for(auto const& r : Kvasir::Mpu::imageLayout()) {
        if(r.begin == r.end) { continue; }
        ++wanted;
        UC_LOG_I("IMGPROT|REGION|{:#010x}..{:#010x}|{}|{}",
                 r.begin,
                 r.end,
                 std::string_view{r.readOnly ? "read-only" : "read/write"},
                 std::string_view{r.execute ? "execute" : "no execute"});
    }
    check(s.regions == wanted && s.invalid == 0, "every non-empty layout region programmed");
    // The printer's start leaves C_DEBUGEN clear for a while (ImageCheck.hpp CoreDebug): past that,
    // and after the turns that follow the bit, the MPU must be off exactly while it is set.
    for(auto const until = Clock::now() + 200ms; Clock::now() < until;) { turn(); }
    auto const settled = Protection::status();
    check(settled.enabled != settled.debuggerAttached,
          "MPU on exactly while no debugger is attached (200 ms in)");

    checkFpu(Request::invalid, "sqrt(-1) raises invalid");
#ifdef __clang__
    checkFpu(Request::nanCompare, "a NaN compared with < raises nothing (clang: vcmp)");
#else
    checkFpu(Request::nanCompare, "a NaN compared with < raises invalid (gcc: vcmpe)");
#endif
    checkFpu(Request::divByZero, "1 / 0 raises divide by zero");
    checkFpu(Request::overflow, "FLT_MAX * 2 raises overflow");

    // The high-water mark: a pass finished, then a 16 KiB call, and the next pass sees it.
    bool const counted    = twoPasses(Clock::now() + 2s);
    auto const freeBefore = Stack::free();
    (void)deepCall();
    bool const recounted = counted && twoPasses(Clock::now() + 2s);
    auto const freeAfter = Stack::free();
    UC_LOG_I("IMGPROT|STACK|size {} B|free {} B, {} B after a {} B call|full scan {} B|{} passes",
             Stack::size(),
             freeBefore,
             freeAfter,
             deepBytes,
             Kvasir::StackUsage::free(),
             Stack::passes());
    check(recounted && freeBefore <= Stack::size() && Stack::size() - freeAfter >= deepBytes
            && freeAfter < freeBefore,
          "a 16 KiB call shows in the next pass");
    check(Kvasir::StackUsage::free() <= freeAfter, "the full scan agrees (or is deeper)");

    // With a debugger on the MPU is off: the call into .bss returns. (On, it is the tour's step.)
    if(!Protection::status().enabled) {
        setOff(Request::executeData);
        check(true, "a call into .bss returns while the MPU is off");
    }
    UC_LOG_I("IMGPROT|DONE|ok={}|fail={}", okCount, failCount);

    HW::Every<Clock> blink{500ms};
    HW::Every<Clock> report{status};
    auto             clearSince = Clock::now();
    bool             wasClear   = false;
    while(true) {
        turn();
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }

        auto const now      = Clock::now();
        bool const attached = Kvasir::Core::Debug::isDebuggerConnected();
        if(attached || !wasClear) { clearSince = now; }
        wasClear = !attached;

        // The tour: on its own for a second, the MPU on, a flash image, a step left.
        if(!ramImage && !attached && now - clearSince > standalone && Protection::status().enabled
           && tour.next < 2)
        {
            tour.next   = tour.next + 1;
            tour.expect = Tour::expectValue;
            UC_LOG_I("IMGPROT|TOUR|setting off step {}", tour.next);
            setOff(tour.next == 1 ? Request::executeData : Request::writeCode);
            tour.expect = 0;
            tour.failed = tour.failed + 1;
            UC_LOG_E("IMGPROT|TOUR|step {} did not fault|FAIL", tour.next);
        }

        if(auto const r = static_cast<Request>(strayRequest); r != Request::none) {
            strayRequest = 0;
            if(r == Request::writeCode && !Protection::status().enabled) {
                UC_LOG_W("IMGPROT|REQUEST|write into the code refused: the MPU is off");
            } else {
                UC_LOG_I("IMGPROT|REQUEST|{}", static_cast<std::uint32_t>(r));
                setOff(r);
            }
        }

        if(report.due()) {
            auto const st = Protection::status();
            auto const c  = FpuMonitor::counts();
            UC_LOG_I(
              "IMGPROT|STATUS|MPU {}|debugger {}|fpu invalid {} divByZero {} overflow {}|stack "
              "free {} B|"
              "tour ok={} fail={}",
              std::string_view{st.enabled ? "on" : "off"},
              std::string_view{st.debuggerAttached ? "attached" : "not attached"},
              c.invalid,
              c.divByZero,
              c.overflow,
              Stack::free(),
              tour.ok,
              tour.failed);
        }
    }
}

template struct Kvasir::Startup::Start<Startup>;
